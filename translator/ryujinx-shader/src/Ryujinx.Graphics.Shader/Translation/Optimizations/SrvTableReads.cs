using Ryujinx.Graphics.Shader.IntermediateRepresentation;
using System.Collections.Generic;
using static Ryujinx.Graphics.Shader.IntermediateRepresentation.OperandHelper;

namespace Ryujinx.Graphics.Shader.Translation.Optimizations
{
    // P3R fork (../../../../../../FORK.md): the game's RHI keeps each stage's shader resource views as {address, size} pairs
    // (16 bytes each) in uniform buffer slot 13. Graphics stages read that table as constant bank 16; NVN2 compute shaders read it
    // through global memory, from their uniform slot 13 entry, which InstEmitAmpere.AMapC0 maps to c[0] + 0x210 + 0x10 * 13.
    // Each such load becomes a read of constant bank 16 at the same offset, so GlobalToStorage traces the buffer addresses taken
    // from the table as it does for the graphics stages (a storage buffer at bank 16, offset 4 * index words), and the runtime binds
    // uniform slot 13 for what else the shader reads there.
    static class SrvTableReads
    {
        private const int SrvSlot = 13;
        private const int SrvBank = 16;
        private const int EntryWord = (0x210 + 0x10 * SrvSlot) / 4; // the table address's low word in c[0]
        private const int BankBytes = 0x10000;

        public static int RunPass(BasicBlock[] blocks)
        {
            int replaced = 0;

            foreach (BasicBlock block in blocks)
            {
                for (LinkedListNode<INode> node = block.Operations.First; node != null; node = node.Next)
                {
                    if (node.Value is not Operation op ||
                        op.Inst != Instruction.Load ||
                        op.StorageKind != StorageKind.GlobalMemory ||
                        op.Dest == null ||
                        op.SourcesCount < 1)
                    {
                        continue;
                    }

                    if ((!TryTableOffset(Utils.FindLastOperation(op.GetSource(0), block), block, out int offset) &&
                         !TryKeptOffset(op.GetSource(0), blocks, out offset)) ||
                        offset < 0 || offset >= BankBytes || (offset & 3) != 0)
                    {
                        continue;
                    }

                    // A new copy in place of the load: the load's StorageKind cannot change, and GlobalToStorage would take a
                    // global memory load turned into a copy for an access through its source.
                    Operation copy = new(Instruction.Copy, op.Dest, Cbuf(SrvBank, offset / 4));
                    LinkedListNode<INode> copyNode = node.List.AddBefore(node, copy);
                    Utils.DeleteNode(node, op);
                    node = copyNode;
                    replaced++;
                }
            }

            return replaced;
        }

        // The table address (plus a constant) that a loop's register may hold or that lies in shared memory over a loop: every way the address
        // can come must lead to the table's entry and the same offset (NS_FX_S0148's simulation: phi(entry + 0x40, the word kept at the
        // thread's place)). A way that leads back to a value already on the walk, with the same constant so far, is the loop's own.
        private static bool TryKeptOffset(Operand address, BasicBlock[] blocks, out int offset)
        {
            int? found = null;
            bool ok = Walk(address, 0, new Dictionary<Operand, int>(), 0);
            offset = found ?? 0;
            return ok && found.HasValue;

            bool Walk(Operand value, int add, Dictionary<Operand, int> on, int depth)
            {
                if (depth > 16)
                {
                    return false;
                }

                if (IsEntry(value))
                {
                    if (found.HasValue && found.Value != add)
                    {
                        return false;
                    }

                    found = add;
                    return true;
                }

                if (value.Type == OperandType.Undefined)
                {
                    return true;
                }

                if (on.TryGetValue(value, out int before))
                {
                    return before == add;
                }

                on.Add(value, add);

                if (value.AsgOp is PhiNode phi)
                {
                    for (int i = 0; i < phi.SourcesCount; i++)
                    {
                        if (!Walk(phi.GetSource(i), add, on, depth + 1))
                        {
                            return false;
                        }
                    }

                    return true;
                }

                if (value.AsgOp is Operation { Inst: Instruction.Copy } copy)
                {
                    return Walk(copy.GetSource(0), add, on, depth + 1);
                }

                if (value.AsgOp is Operation { Inst: Instruction.Add } sum)
                {
                    Operand a = sum.GetSource(0), b = sum.GetSource(1);

                    if (b.Type == OperandType.Constant)
                    {
                        return Walk(a, add + b.Value, on, depth + 1);
                    }

                    return a.Type == OperandType.Constant && Walk(b, add + a.Value, on, depth + 1);
                }

                if (value.AsgOp is Operation { Inst: Instruction.Load, StorageKind: StorageKind.SharedMemory } load)
                {
                    bool any = false;

                    foreach (Operand kept in BindlessElimination.KeptValues(load, blocks))
                    {
                        if (!Walk(kept, add, on, depth + 1))
                        {
                            return false;
                        }

                        any = true;
                    }

                    if (!any && System.Environment.GetEnvironmentVariable("DMSH_BINDLESS_TRACE") != null)
                    {
                        System.Console.Error.WriteLine($"table address: nothing kept at {BindlessElimination.Describe(value, 0)}");
                    }

                    return any;
                }

                if (System.Environment.GetEnvironmentVariable("DMSH_BINDLESS_TRACE") != null)
                {
                    System.Console.Error.WriteLine($"table address: no way through {BindlessElimination.Describe(value, 0)}");
                }

                return false;
            }
        }

        private static bool IsEntry(Operand o)
        {
            return o.Type == OperandType.ConstantBuffer && o.GetCbufSlot() == 0 && o.GetCbufOffset() == EntryWord;
        }

        // The table address plus constants: one add (entry + 0x40) or a chain, as when the 64-bit address is advanced first and the load
        // has an immediate offset (UIADD3 UR4, c[0x0][0xe0], 0x30; LDG [UR4 - 0x10]: the SRV words of a compute shader's UAVs).
        private static bool TryTableOffset(Operand address, BasicBlock block, out int offset)
        {
            offset = 0;

            for (int depth = 0; depth < 8; depth++)
            {
                if (IsEntry(address))
                {
                    return true;
                }

                if (address.AsgOp is Operation copy && copy.Inst == Instruction.Copy)
                {
                    address = Utils.FindLastOperation(copy.GetSource(0), block);
                    continue;
                }

                if (address.AsgOp is not Operation add || add.Inst != Instruction.Add)
                {
                    return false;
                }

                Operand a = Utils.FindLastOperation(add.GetSource(0), block);
                Operand b = Utils.FindLastOperation(add.GetSource(1), block);

                if (b.Type == OperandType.Constant)
                {
                    offset += b.Value;
                    address = a;
                }
                else if (a.Type == OperandType.Constant)
                {
                    offset += a.Value;
                    address = b;
                }
                else
                {
                    return false;
                }
            }

            return false;
        }
    }
}
