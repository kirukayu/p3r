//! What a material is made with: its numbers and colours by their names, read out of a package that was cooked for the PC. Its shaders are of no use here, but most such materials differ from the game's own in these values
//! alone, and the port can feed the game's material with them (colours.txt, "material").
//!
//! A material keeps them in the image of its shaders' map, an instance in its properties. The bytes come out of a download: nothing in them is taken for granted.

/// names: the package's; data: the export of the class Material or MaterialInstanceConstant, from its first property on.
/// One number, or a colour of four, for each parameter.
pub fn values(names: &[&str], data: &[u8]) -> Option<Vec<(String, Vec<f32>)>> {
    let mut out = Vec::new();
    let r = Reader { names, b: data };
    let (props, end) = r.list(0, 0)?;
    let mut instance = false;
    for p in &props {
        let n = match p.name {
            "VectorParameterValues" => 4,
            "ScalarParameterValues" => 1,
            _ => continue,
        };
        instance = true;
        if p.kind == "ArrayProperty" && p.of == "StructProperty" {
            r.given(p, n, &mut out)?;
        }
    }
    if props.iter().any(|p| p.name == "Parent") || instance {
        return Some(out);
    }
    fed(data, end, &mut out)?;
    Some(out)
}

fn word(b: &[u8], at: usize) -> Option<u32> {
    Some(u32::from_le_bytes(b.get(at..at.checked_add(4)?)?.try_into().ok()?))
}

fn float(b: &[u8], at: usize) -> Option<f32> {
    Some(f32::from_bits(word(b, at)?)).filter(|v| v.is_finite())
}

struct Reader<'a> {
    names: &'a [&'a str],
    b: &'a [u8],
}

struct Prop<'a> {
    name: &'a str,
    kind: &'a str,
    /// What a struct or a list is of.
    of: &'a str,
    at: usize,
}

impl<'a> Reader<'a> {
    fn name(&self, at: usize) -> Option<&'a str> {
        self.names.get((word(self.b, at)? & 0x3FFF_FFFF) as usize).copied()
    }

    /// The properties from `at` on, and where they end.
    fn list(&self, mut at: usize, deep: u32) -> Option<(Vec<Prop<'a>>, usize)> {
        let mut out = Vec::new();
        if deep > 8 {
            return None;
        }
        loop {
            let name = self.name(at)?;
            if name == "None" {
                return Some((out, at + 8));
            }
            let kind = self.name(at + 8)?;
            let size = word(self.b, at + 16)? as usize;
            at += 24;
            let of = match kind {
                "StructProperty" | "ByteProperty" | "EnumProperty" | "ArrayProperty" | "SetProperty" | "MapProperty" => self.name(at)?,
                _ => "",
            };
            at += match kind {
                "StructProperty" => 24,
                "ByteProperty" | "EnumProperty" | "ArrayProperty" | "SetProperty" => 8,
                "MapProperty" => 16,
                "BoolProperty" => 1,
                _ => 0,
            };
            at += if *self.b.get(at)? == 0 { 1 } else { 17 };
            out.push(Prop { name, kind, of, at });
            at = at.checked_add(size).filter(|&e| e <= self.b.len())?;
        }
    }

    /// An instance's own values: a list of {ParameterInfo {Name}, ParameterValue}.
    fn given(&self, p: &Prop, n: usize, out: &mut Vec<(String, Vec<f32>)>) -> Option<()> {
        let many = word(self.b, p.at)?;
        let mut at = p.at + 4 + 49; /* the list's own head */
        for _ in 0..many {
            let (one, end) = self.list(at, 1)?;
            at = end;
            let mut name = None;
            let mut value = None;
            for q in &one {
                match q.name {
                    "ParameterInfo" => {
                        let (info, _) = self.list(q.at, 2)?;
                        name = info.iter().find(|i| i.name == "Name").and_then(|i| Some((self.name(i.at)?, word(self.b, i.at + 4)?)));
                    }
                    "ParameterValue" => value = (0..n).map(|i| float(self.b, q.at + 4 * i)).collect::<Option<Vec<_>>>(),
                    _ => {}
                }
            }
            if let (Some((name, no)), Some(value)) = (name, value) {
                out.push((if no > 0 { format!("{name}_{}", no - 1) } else { name.to_string() }, value));
            }
        }
        Some(())
    }
}

/// Behind a material's properties: its shaders' maps, with names of their own; in the image of a map the lists of the parameters.
fn fed(b: &[u8], end: usize, out: &mut Vec<(String, Vec<f32>)>) -> Option<()> {
    let mut at = end + if word(b, end)? == 0 { 4 } else { 20 };
    if !(1..16).contains(&word(b, at)?) {
        return None;
    }
    let many = word(b, at + 4)?;
    at += 8;
    let mut names = Vec::new();
    for _ in 0..many.min(4096) {
        let n = word(b, at)? as i32;
        at += 4;
        let bytes = if n >= 0 { n as usize } else { (n.unsigned_abs() as usize).checked_mul(2)? };
        let s = b.get(at..at.checked_add(bytes)?)?;
        names.push(if n >= 0 {
            s.iter().take_while(|&&c| c != 0).map(|&c| c as char).collect()
        } else {
            String::from_utf16_lossy(&s.chunks_exact(2).map(|c| u16::from_le_bytes([c[0], c[1]])).take_while(|&c| c != 0).collect::<Vec<_>>())
        });
        at += bytes + 4; /* and the name's two short sums */
    }
    let places = word(b, at)? as usize;
    at = at.checked_add(4)?.checked_add(places.checked_mul(6)?)?;
    let size = word(b, at)? as usize;
    let b = b.get(at + 4..(at + 4).checked_add(size)?)?;
    /* the first map: its size stands before its image, behind it are the names and where in it they belong */
    for p in 0..256 {
        let n = word(b, p)? as usize;
        if n >= 0x100
            && let Some(image) = b.get(p + 4..(p + 4).saturating_add(n))
            && let Some(by) = named(b, p + 4 + n, n, &names)
        {
            list(image, &by, 0x90, 0x18, 1, out)?;
            return list(image, &by, 0xA0, 0x24, 4, out);
        }
    }
    None
}

fn named(b: &[u8], at: usize, size: usize, names: &[String]) -> Option<std::collections::HashMap<usize, String>> {
    let (tables, many) = (word(b, at)?, word(b, at.checked_add(4)?)?);
    let mut at = at + 12;
    let mut out = std::collections::HashMap::new();
    if tables > 4096 || many == 0 || many > 4096 {
        return None;
    }
    for _ in 0..tables {
        let n = word(b, at + 8)? as usize;
        at = at.checked_add(12)?.checked_add(n.checked_mul(8)?).filter(|&e| e <= b.len())?;
    }
    for _ in 0..many {
        let (i, no, n) = (word(b, at)?, word(b, at + 4)?, word(b, at + 8)?);
        at += 12;
        let name = names.get(i as usize)?;
        let name = if no > 0 { format!("{name}_{}", no - 1) } else { name.clone() };
        for _ in 0..n {
            let to = word(b, at)? as usize;
            at += 4;
            if to >= size {
                return None;
            }
            out.insert(to, name.clone());
        }
    }
    Some(out)
}

/// head: where in the image a list has its head: how far off it is, how many it has. Each of its lines begins with a name.
fn list(image: &[u8], by: &std::collections::HashMap<usize, String>, head: usize, step: usize, n: usize, out: &mut Vec<(String, Vec<f32>)>) -> Option<()> {
    let (far, many) = (word(image, head)?, word(image, head + 8)? as usize);
    if many == 0 {
        return Some(());
    }
    if far & 1 == 0 || word(image, head + 4)? != 0 || many > 4096 {
        return None;
    }
    let at = head + (far >> 1) as usize;
    for i in 0..many {
        let e = at + step * i;
        let name = by.get(&e)?;
        out.push((name.clone(), (0..n).map(|k| float(image, e + 0x14 + 4 * k)).collect::<Option<Vec<_>>>()?));
    }
    Some(())
}

#[cfg(test)]
mod tests {
    use super::*;

    const N: [&str; 14] = [
        "None", "Parent", "ObjectProperty", "VectorParameterValues", "ScalarParameterValues", "ArrayProperty", "StructProperty", "ParameterInfo", "ParameterValue", "Name", "NameProperty", "LinearColor", "Tint", "FloatProperty",
    ];

    fn name(s: &str) -> Vec<u8> {
        [(N.iter().position(|n| *n == s).unwrap() as u32).to_le_bytes(), 0u32.to_le_bytes()].concat()
    }

    fn tag(n: &str, kind: &str, head: &[u8], v: &[u8]) -> Vec<u8> {
        [&name(n)[..], &name(kind), &(v.len() as u32).to_le_bytes(), &[0; 4], head, &[0], v].concat()
    }

    fn floats(v: &[f32]) -> Vec<u8> {
        v.iter().flat_map(|f| f.to_le_bytes()).collect()
    }

    fn of_struct(s: &str) -> Vec<u8> {
        [&name(s)[..], &[0; 16]].concat()
    }

    fn instance() -> Vec<u8> {
        let info = [tag("Name", "NameProperty", &[], &name("Tint")), name("None")].concat();
        let info = tag("ParameterInfo", "StructProperty", &of_struct("ParameterInfo"), &info);
        let one = [&info[..], &tag("ParameterValue", "StructProperty", &of_struct("LinearColor"), &floats(&[9.0, 0.0, 3.5, 1.0])), &name("None")].concat();
        let two = [&info[..], &tag("ParameterValue", "FloatProperty", &[], &floats(&[0.25])), &name("None")].concat();
        let list = |s: &str, one: &[u8]| {
            let head = [&name(s)[..], &name("StructProperty"), &(one.len() as u32).to_le_bytes(), &[0; 4], &of_struct("ParameterValue"), &[0]].concat();
            tag(s, "ArrayProperty", &name("StructProperty"), &[&1u32.to_le_bytes()[..], &head, one].concat())
        };
        [&tag("Parent", "ObjectProperty", &[], &[1, 0, 0, 0])[..], &list("VectorParameterValues", &one), &list("ScalarParameterValues", &two), &name("None"), &[0; 4]].concat()
    }

    fn material() -> Vec<u8> {
        let mut image = vec![0u8; 0x140];
        let mut head = |at: usize, to: usize, n: u32| {
            image[at..at + 4].copy_from_slice(&(((to - at) as u32) << 1 | 1).to_le_bytes());
            image[at + 8..at + 12].copy_from_slice(&n.to_le_bytes());
        };
        head(0x90, 0xC0, 2);
        head(0xA0, 0xF0, 1);
        image[0xC0 + 0x14..0xC0 + 0x18].copy_from_slice(&0.5f32.to_le_bytes());
        image[0xD8 + 0x14..0xD8 + 0x18].copy_from_slice(&2.0f32.to_le_bytes());
        image[0xF0 + 0x14..0xF0 + 0x24].copy_from_slice(&floats(&[1.0, 0.25, 0.5, 1.0]));
        let mut b = [&name("None")[..], &[0; 4], &1u32.to_le_bytes(), &3u32.to_le_bytes()].concat();
        for s in ["Speed", "Depth", "Rim Colour"] {
            b.extend([&(s.len() as u32 + 1).to_le_bytes()[..], s.as_bytes(), &[0, 7, 7, 7, 7]].concat());
        }
        b.extend([&1u32.to_le_bytes()[..], &[0, 0, 0, 0, 3, 4]].concat());
        let mut m = vec![1u8, 0, 0, 0, 1, 0, 0, 0, 9, 9, 9, 9];
        m.extend((image.len() as u32).to_le_bytes());
        m.extend(&image);
        m.extend([1u32, 3, 0, 5, 5, 1, 0, 0].iter().flat_map(|v| v.to_le_bytes()));
        for (i, no, to) in [(0u32, 0u32, 0xC0u32), (1, 3, 0xD8), (2, 0, 0xF0)] {
            m.extend([i, no, 1, to].iter().flat_map(|v| v.to_le_bytes()));
        }
        b.extend((m.len() as u32).to_le_bytes());
        b.extend(m);
        b.extend([0; 32]);
        b
    }

    #[test]
    fn an_instance_says_it_in_its_properties() {
        assert_eq!(values(&N, &instance()).unwrap(), [("Tint".to_string(), vec![9.0, 0.0, 3.5, 1.0]), ("Tint".to_string(), vec![0.25])]);
    }

    #[test]
    fn a_material_in_its_image() {
        assert_eq!(values(&N, &material()).unwrap(), [("Speed".to_string(), vec![0.5]), ("Depth_2".to_string(), vec![2.0]), ("Rim Colour".to_string(), vec![1.0, 0.25, 0.5, 1.0])]);
    }

    /// Cut off anywhere, or with any byte another: an answer, never a fall.
    #[test]
    fn broken_ones() {
        for whole in [instance(), material()] {
            for n in 0..whole.len() {
                values(&N, &whole[..n]);
                for v in [0, 1, 0x7F, 0xFF] {
                    let mut b = whole.clone();
                    b[n] = v;
                    values(&N, &b);
                }
            }
        }
    }
}
