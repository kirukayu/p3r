//! What the programs of these mods do with their folders, as it stands in recipes.txt: recipe <mod> ...
fn main() {
    for a in std::env::args().skip(1) {
        match engine::mods::recipe(std::path::Path::new(&a)) {
            Some(r) => println!("{r}"),
            None => println!("# {a}: nothing\n"),
        }
    }
}
