//! What Phosphor's Direct3D passes share, used inside games and by the screen copy: compiling the shaders, which picture
//! formats can be filtered, and the Direct3D 11 pass.

#[cfg(windows)]
pub mod d3d11;
#[cfg(windows)]
pub mod format;
pub mod hdr;
#[cfg(windows)]
pub mod shader;
