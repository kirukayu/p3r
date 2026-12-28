using Ryujinx.Graphics.Shader.IntermediateRepresentation;
using System.Collections.Generic;
using static Ryujinx.Graphics.Shader.IntermediateRepresentation.OperandHelper;

namespace Ryujinx.Graphics.Shader.Translation.Optimizations
{
    // P3R fork (../../../../../../FORK.md): an NVN2 compute shader's constant bank 1 holds the constants compiled into its binary
    // (the job's c1 segment, IGpuAccessor.ConstantBuffer1Read). Atlus's compute shaders take the offsets of their UAV words in the shader
    // resource view table from it (LDG [c[0x0][0xe0] + c[0x1][0x0] - 0x40]), so reads of bank 1 within the segment become constants
    // before SrvTableReads, which then sees the table address plus a constant.
    static class C1Constants
    {
        private const int Bank = 1;

        public static int RunPass(BasicBlock[] blocks, IGpuAccessor gpuAccessor)
        {
            int size = gpuAccessor.QueryConstantBuffer1Size();

            if (size <= 0)
            {
                return 0;
            }

            int replaced = 0;

            foreach (BasicBlock block in blocks)
            {
                for (LinkedListNode<INode> node = block.Operations.First; node != null; node = node.Next)
                {
                    if (node.Value is not Operation op)
                    {
                        continue;
                    }

                    for (int i = 0; i < op.SourcesCount; i++)
                    {
                        Operand src = op.GetSource(i);

                        if (src == null || src.Type != OperandType.ConstantBuffer || src.GetCbufSlot() != Bank)
                        {
                            continue;
                        }

                        int offset = src.GetCbufOffset() * 4;

                        if (offset < 0 || offset + 4 > size)
                        {
                            continue;
                        }

                        op.SetSource(i, Const((int)gpuAccessor.ConstantBuffer1Read(offset)));
                        replaced++;
                    }
                }
            }

            return replaced;
        }
    }
}
