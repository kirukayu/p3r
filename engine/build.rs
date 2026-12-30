// Two small libraries as their authors released them: the mesh simplifier (meshoptimizer 0.22 by Arseny Kapoulkine, MIT) and zlib's
// format, quick and tight (libdeflate 1.27 by Eric Biggers, MIT). And one file of the port's own runtime, which reads the player's saves on both sides.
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
    library("meshoptimizer", "meshoptimizer", &["simplifier.cpp", "vcacheoptimizer.cpp", "allocator.cpp"], &|c| {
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
    library("saves", "../runtime/src/common", &["save_steam.c"], &|c| {
        c.include("../runtime/include").std("c11");
    });
}
