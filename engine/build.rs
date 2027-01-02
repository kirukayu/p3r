// Six libraries as their authors released them: the mesh simplifier (meshoptimizer 0.22 by Arseny Kapoulkine, MIT), zlib's format, quick and
// tight (libdeflate 1.27 by Eric Biggers, MIT), the reader of .7z files (LZMA SDK 26.07 by Igor Pavlov, public domain), and the packer of pictures
// (bc7enc by Rich Geldreich, MIT or public domain). And two files of the port's own runtime, which are the same on both
// sides: one reads the player's saves, one knows how the sounds are packed.
fn main() {
    let here = std::env::var("CARGO_MANIFEST_DIR").unwrap();
    let library = |name: &str, dir: &str, files: &[&str], more: &dyn Fn(&mut cc::Build)| {
        let mut c = cc::Build::new();
        c.opt_level(2).warnings(false).define("NDEBUG", None);
        // the same bytes in whatever folder this is built
        c.flag_if_supported("/experimental:deterministic").flag_if_supported(format!("/pathmap:{here}=engine"));
        c.flag_if_supported(format!("-ffile-prefix-map={here}=engine"));
        // ARM processors multiply and add in one, which rounds once: the models would come out otherwise there
        c.flag_if_supported("-ffp-contract=off");
        more(&mut c);
        for f in files {
            c.file(format!("{dir}/{f}"));
        }
        c.compile(name);
        println!("cargo:rerun-if-changed={dir}");
    };
    library("meshoptimizer", "meshoptimizer", &["simplifier.cpp", "vcacheoptimizer.cpp", "indexcodec.cpp", "allocator.cpp"], &|c| {
        c.cpp(true);
    });
    library(
        "deflate",
        "libdeflate/lib",
        &["adler32.c", "deflate_compress.c", "deflate_decompress.c", "utils.c", "zlib_compress.c", "zlib_decompress.c", "x86/cpu_features.c", "arm/cpu_features.c"],
        &|c| {
            c.include("libdeflate").std("c11").flag_if_supported("/experimental:c11atomics");
        },
    );
    library(
        "seven",
        "lzma",
        &["seven.c", "7zAlloc.c", "7zArcIn.c", "7zBuf.c", "7zCrc.c", "7zCrcOpt.c", "7zDec.c", "7zStream.c", "Bcj2.c", "Bra.c", "Bra86.c", "CpuArch.c", "Delta.c", "Lzma2Dec.c", "LzmaDec.c", "Ppmd7.c", "Ppmd7Dec.c"],
        &|c| {
            c.define("Z7_PPMD_SUPPORT", None);
        },
    );
    library("bc7enc", "bc7enc", &["bc7enc.cpp", "whole.cpp"], &|c| {
        c.cpp(true);
    });
    library(
        "zstandard",
        "zstd",
        &[
            "common/debug.c", "common/entropy_common.c", "common/error_private.c", "common/fse_decompress.c", "common/pool.c", "common/threading.c", "common/xxhash.c", "common/zstd_common.c",
            "compress/fse_compress.c", "compress/hist.c", "compress/huf_compress.c", "compress/zstd_compress.c", "compress/zstd_compress_literals.c", "compress/zstd_compress_sequences.c",
            "compress/zstd_compress_superblock.c", "compress/zstd_double_fast.c", "compress/zstd_fast.c", "compress/zstd_lazy.c", "compress/zstd_ldm.c", "compress/zstd_opt.c", "compress/zstd_preSplit.c",
            "decompress/huf_decompress.c", "decompress/zstd_ddict.c", "decompress/zstd_decompress.c", "decompress/zstd_decompress_block.c",
        ],
        &|c| {
            c.define("ZSTD_DISABLE_ASM", None).define("XXH_NAMESPACE", "ZSTD_").define("ZSTD_LEGACY_SUPPORT", "0").include("zstd").opt_level(3);
        },
    );
    library("sounds", "../runtime/src/common", &["hcz.c"], &|c| {
        c.include("../runtime/include").std("c11");
    });
    films(&here);
    library("saves", "../runtime/src/common", &["save_steam.c"], &|c| {
        c.include("../runtime/include").std("c11");
    });
}

/// What reads the game's films and what writes them anew: the decoder of OpenH264 2.7 by Cisco (BSD-2-Clause) and x264 (stable of April 2025, b35605ac; GPL-2.0 or later), each with a
/// door of our own to it (films.cpp, films.c). Their quick paths for x86 are written for nasm, those for Apple's processors for the C compiler itself. Without them the films come out the same, only many times as slowly.
fn films(here: &str) {
    let var = |n: &str| std::env::var(n).unwrap_or_default();
    let (arch, family, system, out) = (var("CARGO_CFG_TARGET_ARCH"), var("CARGO_CFG_TARGET_FAMILY"), var("CARGO_CFG_TARGET_OS"), std::path::PathBuf::from(var("OUT_DIR")));
    for d in ["openh264", "x264"] {
        println!("cargo:rerun-if-changed={d}");
    }
    println!("cargo:rerun-if-env-changed=NASM");
    let nasm = std::env::var_os("NASM").unwrap_or_else(|| "nasm".into());
    let quick = arch == "x86_64" && std::process::Command::new(&nasm).arg("-v").output().is_ok_and(|o| o.status.success());
    if arch == "x86_64" && !quick {
        println!("cargo:warning=nasm is not there (nasm.us, or NASM=<its path>): a smaller game will take many times as long to build");
    }
    let windows = family == "windows";
    let arm = arch == "aarch64" && !windows;
    let form = if windows { "win64" } else if system == "macos" { "macho64" } else { "elf64" };
    let assemble = |name: &str, f: &str, more: &[&str]| {
        let to = out.join(format!("{name}_{}.o", f.rsplit(['/', '\\']).next().unwrap()));
        let mut n = std::process::Command::new(&nasm);
        n.args(["--reproducible", "-f", form]).args(more).args((system == "macos").then_some("-DPREFIX")).arg("-o").arg(&to).arg(f);
        assert!(n.status().is_ok_and(|s| s.success()), "nasm: {f}");
        to
    };
    let same = |c: &mut cc::Build| {
        c.opt_level(2).warnings(false).define("NDEBUG", None);
        for f in ["/experimental:deterministic", &format!("/pathmap:{here}=engine"), &format!("-ffile-prefix-map={here}=engine"), "-fno-strict-aliasing", "-ffp-contract=off"] {
            c.flag_if_supported(f);
        }
    };

    // the one that reads; who needs whom, in the order a linker wants
    for (name, inside) in [("decoder", &["decoder/core/inc", "decoder/plus/inc"][..]), ("common", &[])] {
        let mut c = cc::Build::new();
        same(c.cpp(true).include("openh264/codec/api/wels").include("openh264/codec/common/inc"));
        for d in inside {
            c.include(format!("openh264/codec/{d}"));
        }
        let mut files = Vec::new();
        every(format!("openh264/codec/{name}").as_ref(), &mut files);
        files.sort();
        c.files(files.iter().filter(|f| f.ends_with(".cpp")));
        if name == "decoder" {
            c.file("openh264/films.cpp");
        }
        if quick {
            c.define("X86_ASM", None);
            for f in files.iter().filter(|f| f.ends_with(".asm") && !f.ends_with("asm_inc.asm")) {
                c.object(assemble(name, f, &["-Iopenh264/codec/common/x86/", if windows { "-DWIN64" } else { "-DUNIX64" }]));
            }
        }
        if arm {
            c.define("HAVE_NEON_AARCH64", None).include("openh264/codec/common/arm64").files(files.iter().filter(|f| f.ends_with("_neon.S")));
        }
        c.compile(&format!("openh264_{name}"));
    }

    // the one that writes: pictures of 8 bits and nothing else
    let on = |names: &str, v: u8| names.split(' ').map(|n| format!("#define {n} {v}\n")).collect::<String>();
    let config = on("ARCH_X86_64 HAVE_MMX __SSE__", quick as u8).lines().filter(|l| !l.ends_with(" 0")).map(|l| format!("{l}\n")).collect::<String>()
        + &on("SYS_WINDOWS HAVE_WIN32THREAD", windows as u8).lines().filter(|l| !l.ends_with("SYS_WINDOWS 0")).map(|l| format!("{l}\n")).collect::<String>()
        + if system == "macos" { "#define SYS_MACOSX 1\n" } else if windows { "#define fseek _fseeki64\n#define ftell _ftelli64\n" } else { "#define SYS_LINUX 1\n" }
        + &on("HAVE_POSIXTHREAD HAVE_MALLOC_H HAVE_STRTOK_R HAVE_SYSCONF", !windows as u8).replace("HAVE_MALLOC_H 1", if system == "macos" { "HAVE_MALLOC_H 0" } else { "HAVE_MALLOC_H 1" })
        + &on("HAVE_THREAD HAVE_LOG2F HAVE_BITDEPTH8 HAVE_GPL HAVE_INTERLACED", 1)
        + "#define STACK_ALIGNMENT 16\n#define CHROMA_FORMAT CHROMA_420\n"
        + if arm { "#define ARCH_AARCH64 1\n#define AS_ARCH_LEVEL armv8-a\n#define HAVE_AARCH64 1\n#define HAVE_NEON 1\n#define HAVE_DOTPROD 1\n#define HAVE_AS_ARCHEXT_DOTPROD_DIRECTIVE 1\n" } else { "" }
        + if arm && system == "linux" { "#define HAVE_GETAUXVAL 1\n" } else { "" };
    let rest = "HAVE_ALTIVEC HAVE_ALTIVEC_H HAVE_ARMV6 HAVE_ARMV6T2 HAVE_NEON HAVE_AARCH64 HAVE_BEOSTHREAD HAVE_SWSCALE HAVE_LAVF HAVE_FFMS HAVE_GPAC HAVE_AVS HAVE_VECTOREXT HAVE_CPU_COUNT HAVE_OPENCL HAVE_THP HAVE_LSMASH HAVE_X86_INLINE_ASM HAVE_AS_FUNC HAVE_INTEL_DISPATCHER HAVE_MSA HAVE_LSX HAVE_MMAP HAVE_WINRT HAVE_VSX HAVE_ARM_INLINE_ASM HAVE_CLOCK_GETTIME HAVE_BITDEPTH10 HAVE_ELF_AUX_INFO HAVE_GETAUXVAL HAVE_SYNC_FETCH_AND_ADD HAVE_DOTPROD HAVE_I8MM HAVE_SVE HAVE_SVE2 HAVE_AS_ARCHEXT_DOTPROD_DIRECTIVE HAVE_AS_ARCHEXT_I8MM_DIRECTIVE HAVE_AS_ARCHEXT_SVE_DIRECTIVE HAVE_AS_ARCHEXT_SVE2_DIRECTIVE";
    let rest: Vec<&str> = rest.split(' ').filter(|n| !config.contains(&format!("#define {n} "))).collect();
    let config = config + &on(&rest.join(" "), 0);
    let own = out.join("x264");
    std::fs::create_dir_all(&own).unwrap();
    std::fs::write(own.join("config.h"), config).unwrap();
    std::fs::write(own.join("x264_config.h"), "#define X264_GPL 1\n#define X264_INTERLACED 1\n#define X264_BIT_DEPTH 8\n#define X264_CHROMA_FORMAT X264_CSP_I420\n#define X264_VERSION \"\"\n#define X264_POINTVER \"0.165.x\"\n").unwrap();
    let mut all = Vec::new();
    let once = ["common/osdep.c", "common/base.c", "common/cpu.c", "common/tables.c", "encoder/api.c", "films.c"];
    let each = [
        "common/mc.c", "common/predict.c", "common/pixel.c", "common/macroblock.c", "common/frame.c", "common/dct.c", "common/cabac.c", "common/common.c", "common/rectangle.c", "common/set.c", "common/quant.c",
        "common/deblock.c", "common/vlc.c", "common/mvpred.c", "common/bitstream.c", "common/threadpool.c", "encoder/analyse.c", "encoder/me.c", "encoder/ratecontrol.c", "encoder/set.c", "encoder/macroblock.c",
        "encoder/cabac.c", "encoder/cavlc.c", "encoder/encoder.c", "encoder/lookahead.c",
    ];
    for (files, own_depth) in [(&once[..], false), (&each[..], true)] {
        let mut c = cc::Build::new();
        same(c.include(&own).include("x264"));
        if c.get_compiler().is_like_msvc() {
            c.flag("/FIfilms_math.h").flag("/std:c11");
        } else {
            c.flag("-include").flag("films_math.h").flag("-std=gnu99").define("_GNU_SOURCE", None);
        }
        c.files(files.iter().map(|f| format!("x264/{f}")));
        if own_depth {
            c.define("HIGH_BIT_DEPTH", "0").define("BIT_DEPTH", "8");
            if quick {
                c.files(["x264/common/x86/mc-c.c", "x264/common/x86/predict-c.c"]);
            }
            if arm {
                c.files(["x264/common/aarch64/asm-offsets.c", "x264/common/aarch64/mc-c.c", "x264/common/aarch64/predict-c.c"]);
            }
        } else if windows {
            c.file("x264/common/win32thread.c");
        }
        all.extend(c.compile_intermediates());
    }
    if quick {
        let flags = ["-Ix264/", "-Ix264/common/x86/", "-DARCH_X86_64=1", "-DSTACK_ALIGNMENT=16", if windows { "-DNOTHING" } else { "-DPIC" }];
        all.push(assemble("x264", "x264/common/x86/cpu-a.asm", &flags));
        for f in ["dct-64", "trellis-64", "bitstream-a", "const-a", "cabac-a", "dct-a", "deblock-a", "mc-a", "mc-a2", "pixel-a", "predict-a", "quant-a", "sad-a"] {
            all.push(assemble("x264", &format!("x264/common/x86/{f}.asm"), &[&flags[..], &["-DBIT_DEPTH=8", "-Dprivate_prefix=x264_8"]].concat()));
        }
    }
    if arm {
        let mut c = cc::Build::new();
        same(c.include(&own).include("x264").define("HIGH_BIT_DEPTH", "0").define("BIT_DEPTH", "8"));
        if system == "macos" {
            c.define("PREFIX", None);
        }
        c.files(["bitstream", "cabac", "dct", "deblock", "mc", "pixel", "predict", "quant"].map(|f| format!("x264/common/aarch64/{f}-a.S")));
        all.extend(c.compile_intermediates());
    }
    cc::Build::new().objects(all).compile("x264");
    if family == "unix" {
        println!("cargo:rustc-link-lib=pthread");
        println!("cargo:rustc-link-lib=m");
    }
}

/// Every file in a folder and the ones in it.
fn every(dir: &std::path::Path, out: &mut Vec<String>) {
    for f in std::fs::read_dir(dir).unwrap().flatten() {
        if f.path().is_dir() { every(&f.path(), out) } else { out.push(f.path().to_string_lossy().replace('\\', "/")) }
    }
}
