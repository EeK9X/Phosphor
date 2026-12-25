include!("../appkit/build/resources.rs");

fn main() {
    println!("cargo:rerun-if-changed=../appkit/build/resources.rs");
    let version = env!("CARGO_PKG_VERSION");
    add_resources(
        "Phosphor-Rust",
        "Phosphor (Rust preview): a CRT look for games",
        version,
        "../../src/app/phosphor.ico",
        "bins",
    );
}
