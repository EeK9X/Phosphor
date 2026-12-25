//! OpenGL games. Not ported yet: they run without the filter.

/// Hooks how OpenGL presents, once opengl32.dll is in the game.
pub fn install() -> bool {
    false
}

/// An OpenGL picture went through the filter in the last second. Some drivers present OpenGL through a DXGI swap chain
/// underneath, which is then left alone.
pub fn recently_presented() -> bool {
    false
}
