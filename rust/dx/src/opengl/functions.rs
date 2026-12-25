//! OpenGL's functions, looked up while the game runs: linking to opengl32.dll would load it into every game.

use std::ffi::{CStr, c_char, c_void};
use std::ptr::null_mut;
use std::sync::OnceLock;
use std::sync::atomic::{AtomicPtr, Ordering::Relaxed};

use phosphor_win::log;
use windows::Win32::Foundation::HMODULE;
use windows::Win32::Graphics::Gdi::HDC;
use windows::Win32::System::LibraryLoader::{GetModuleHandleW, GetProcAddress};
use windows::core::{BOOL, PCSTR, w};

/// An OpenGL context.
pub type Context = *mut c_void;
pub type Fence = *mut c_void;

type Any = unsafe extern "system" fn() -> isize;

macro_rules! functions {
    ($(#[$about:meta])* $table:ident { $($name:ident = $gl:literal($($argument:ty),*) $(-> $gives:ty)?;)* }) => {
        $(#[$about])*
        #[derive(Clone, Copy)]
        pub struct $table {
            $(pub $name: unsafe extern "system" fn($($argument),*) $(-> $gives)?,)*
        }
        impl $table {
            /// `None` when one is missing.
            fn find(look_up: impl Fn(&CStr) -> Option<Any>) -> Option<$table> {
                Some($table {
                    // SAFETY: the function with this name has this type.
                    $($name: unsafe {
                        std::mem::transmute::<Any, unsafe extern "system" fn($($argument),*) $(-> $gives)?>(look_up($gl)?)
                    },)*
                })
            }
        }
    };
}

functions! {
    /// What opengl32.dll itself has.
    Basic {
        create_context = c"wglCreateContext"(HDC) -> Context;
        delete_context = c"wglDeleteContext"(Context) -> BOOL;
        make_current = c"wglMakeCurrent"(HDC, Context) -> BOOL;
        current_context = c"wglGetCurrentContext"() -> Context;
        current_dc = c"wglGetCurrentDC"() -> HDC;
        proc_address = c"wglGetProcAddress"(PCSTR) -> Option<Any>;
        share_lists = c"wglShareLists"(Context, Context) -> BOOL;
        swap_buffers = c"wglSwapBuffers"(HDC) -> BOOL;
        swap_layer_buffers = c"wglSwapLayerBuffers"(HDC, u32) -> BOOL;
        get_integer = c"glGetIntegerv"(u32, *mut i32);
        viewport = c"glViewport"(i32, i32, i32, i32);
        draw_arrays = c"glDrawArrays"(u32, i32, i32);
        gen_textures = c"glGenTextures"(i32, *mut u32);
        delete_textures = c"glDeleteTextures"(i32, *const u32);
        bind_texture = c"glBindTexture"(u32, u32);
        tex_image = c"glTexImage2D"(u32, i32, i32, i32, i32, i32, u32, u32, *const c_void);
        tex_parameter = c"glTexParameteri"(u32, u32, i32);
        flush = c"glFlush"();
        draw_buffer = c"glDrawBuffer"(u32);
        read_buffer = c"glReadBuffer"(u32);
        read_pixels = c"glReadPixels"(i32, i32, i32, i32, u32, u32, *mut c_void);
        pixel_store = c"glPixelStorei"(u32, i32);
    }
}
functions! {
    /// OpenGL 3.3, which the filter needs.
    Modern {
        create_shader = c"glCreateShader"(u32) -> u32;
        shader_source = c"glShaderSource"(u32, i32, *const *const c_char, *const i32);
        compile_shader = c"glCompileShader"(u32);
        get_shader = c"glGetShaderiv"(u32, u32, *mut i32);
        shader_log = c"glGetShaderInfoLog"(u32, i32, *mut i32, *mut c_char);
        delete_shader = c"glDeleteShader"(u32);
        create_program = c"glCreateProgram"() -> u32;
        delete_program = c"glDeleteProgram"(u32);
        attach_shader = c"glAttachShader"(u32, u32);
        link_program = c"glLinkProgram"(u32);
        get_program = c"glGetProgramiv"(u32, u32, *mut i32);
        program_log = c"glGetProgramInfoLog"(u32, i32, *mut i32, *mut c_char);
        use_program = c"glUseProgram"(u32);
        uniform_location = c"glGetUniformLocation"(u32, *const c_char) -> i32;
        uniform_int = c"glUniform1i"(i32, i32);
        gen_buffers = c"glGenBuffers"(i32, *mut u32);
        delete_buffers = c"glDeleteBuffers"(i32, *const u32);
        bind_buffer = c"glBindBuffer"(u32, u32);
        buffer_data = c"glBufferData"(u32, isize, *const c_void, u32);
        bind_buffer_base = c"glBindBufferBase"(u32, u32, u32);
        map_buffer = c"glMapBufferRange"(u32, isize, isize, u32) -> *const u8;
        unmap_buffer = c"glUnmapBuffer"(u32) -> u8;
        uniform_block = c"glGetUniformBlockIndex"(u32, *const c_char) -> u32;
        uniform_block_binding = c"glUniformBlockBinding"(u32, u32, u32);
        active_texture = c"glActiveTexture"(u32);
        gen_vertex_arrays = c"glGenVertexArrays"(i32, *mut u32);
        bind_vertex_array = c"glBindVertexArray"(u32);
        gen_framebuffers = c"glGenFramebuffers"(i32, *mut u32);
        bind_framebuffer = c"glBindFramebuffer"(u32, u32);
        framebuffer_texture = c"glFramebufferTexture2D"(u32, u32, u32, u32, i32);
        framebuffer_status = c"glCheckFramebufferStatus"(u32) -> u32;
        blit_framebuffer = c"glBlitFramebuffer"(i32, i32, i32, i32, i32, i32, i32, i32, u32, u32);
        framebuffer_attachment = c"glGetFramebufferAttachmentParameteriv"(u32, u32, u32, *mut i32);
        fence = c"glFenceSync"(u32, u32) -> Fence;
        wait_fence = c"glWaitSync"(Fence, u32, u64);
        ask_fence = c"glClientWaitSync"(Fence, u32, u64) -> u32;
        delete_fence = c"glDeleteSync"(Fence);
    }
}
functions! {
    /// What the filter costs, on drivers that can tell.
    Timing {
        gen_queries = c"glGenQueries"(i32, *mut u32);
        begin_query = c"glBeginQuery"(u32, u32);
        end_query = c"glEndQuery"(u32);
        query_int = c"glGetQueryObjectiv"(u32, u32, *mut i32);
        query_long = c"glGetQueryObjectui64v"(u32, u32, *mut u64);
    }
}

/// `wglCreateContextAttribsARB`: how newer contexts are made.
pub type CreateContext = unsafe extern "system" fn(HDC, Context, *const i32) -> Context;

pub struct Gl {
    pub basic: Basic,
    pub modern: Modern,
    pub timing: Option<Timing>,
    pub create_context: Option<CreateContext>,
}

/// opengl32.dll's own functions. `None` when the DLL isn't there or lacks one.
pub fn basic() -> Option<&'static Basic> {
    static BASIC: OnceLock<Option<Basic>> = OnceLock::new();
    BASIC
        .get_or_init(|| {
            // SAFETY: the DLL is the game's and stays loaded; the names end in a zero.
            let dll: HMODULE = unsafe { GetModuleHandleW(w!("opengl32.dll")) }.ok()?;
            Basic::find(|name| unsafe { GetProcAddress(dll, PCSTR(name.as_ptr().cast())) })
        })
        .as_ref()
}

static ALL: OnceLock<Gl> = OnceLock::new();

/// Everything, if it was found before.
pub fn known() -> Option<&'static Gl> {
    ALL.get()
}

/// Everything. Asked with the game's context `current`: a driver only tells its functions to a context, and a first
/// context may be an old one that has none of them.
pub fn all(current: Context) -> Option<&'static Gl> {
    static LACKING: AtomicPtr<c_void> = AtomicPtr::new(null_mut());
    if let Some(gl) = ALL.get() {
        return Some(gl);
    }
    if LACKING.load(Relaxed) == current {
        return None;
    }
    let basic = basic()?;
    let look_up = |name: &CStr| {
        // SAFETY: the name ends in a zero, and a context is current.
        let found = unsafe { (basic.proc_address)(PCSTR(name.as_ptr().cast())) };
        // Some drivers answer 1, 2, 3 or -1 for "no such function".
        found.filter(|f| !matches!(*f as usize as isize, -1..=3))
    };
    let Some(modern) = Modern::find(look_up) else {
        LACKING.store(current, Relaxed);
        log!("OpenGL: the driver lacks OpenGL 3.3; the filter stays off.");
        return None;
    };
    // SAFETY: the function has this type.
    let create = look_up(c"wglCreateContextAttribsARB").map(|f| unsafe { std::mem::transmute::<Any, CreateContext>(f) });
    Some(ALL.get_or_init(|| Gl { basic: *basic, modern, timing: Timing::find(look_up), create_context: create }))
}

pub const BACK: u32 = 0x0405;
pub const BACK_LEFT: u32 = 0x0402;
pub const CLAMP_TO_EDGE: i32 = 0x812F;
pub const COLOR_ATTACHMENT0: u32 = 0x8CE0;
pub const COLOR_BUFFER_BIT: u32 = 0x4000;
pub const COMPILE_STATUS: u32 = 0x8B81;
pub const DRAW_FRAMEBUFFER: u32 = 0x8CA9;
pub const FLOAT: i32 = 0x1406;
pub const FRAGMENT_SHADER: u32 = 0x8B30;
pub const FRAMEBUFFER: u32 = 0x8D40;
pub const FRAMEBUFFER_ATTACHMENT_COMPONENT_TYPE: u32 = 0x8211;
pub const FRAMEBUFFER_ATTACHMENT_RED_SIZE: u32 = 0x8212;
pub const FRAMEBUFFER_COMPLETE: u32 = 0x8CD5;
pub const FENCE_ALREADY_SIGNALED: u32 = 0x911A;
pub const FENCE_CONDITION_SATISFIED: u32 = 0x911C;
pub const INVALID_INDEX: u32 = u32::MAX;
pub const LINEAR: i32 = 0x2601;
pub const LINK_STATUS: u32 = 0x8B82;
pub const MAP_READ_BIT: u32 = 1;
pub const NEAREST: u32 = 0x2600;
pub const PACK_ALIGNMENT: u32 = 0x0D05;
pub const PIXEL_PACK_BUFFER: u32 = 0x88EB;
pub const QUERY_RESULT: u32 = 0x8866;
pub const QUERY_RESULT_AVAILABLE: u32 = 0x8867;
pub const READ_FRAMEBUFFER: u32 = 0x8CA8;
pub const RGB10_A2: u32 = 0x8059;
pub const RGBA: u32 = 0x1908;
pub const RGBA16F: u32 = 0x881A;
pub const RGBA8: u32 = 0x8058;
pub const SAMPLES: u32 = 0x80A9;
pub const STREAM_DRAW: u32 = 0x88E0;
pub const STREAM_READ: u32 = 0x88E1;
pub const SYNC_GPU_COMMANDS_COMPLETE: u32 = 0x9117;
pub const TEXTURE0: u32 = 0x84C0;
pub const TEXTURE_2D: u32 = 0x0DE1;
pub const TEXTURE_MAG_FILTER: u32 = 0x2800;
pub const TEXTURE_MAX_LEVEL: u32 = 0x813D;
pub const TEXTURE_MIN_FILTER: u32 = 0x2801;
pub const TEXTURE_WRAP_S: u32 = 0x2802;
pub const TEXTURE_WRAP_T: u32 = 0x2803;
pub const TIMEOUT_IGNORED: u64 = u64::MAX;
pub const TIME_ELAPSED: u32 = 0x88BF;
pub const TRIANGLES: u32 = 4;
pub const UNIFORM_BUFFER: u32 = 0x8A11;
pub const UNSIGNED_BYTE: u32 = 0x1401;
pub const VERTEX_SHADER: u32 = 0x8B31;

/// For `CreateContext`: OpenGL 3.3, core profile.
pub const CONTEXT_3_3: [i32; 7] = [0x2091, 3, 0x2092, 3, 0x9126, 1, 0];
/// For `wglSwapLayerBuffers`: the window's own picture.
pub const SWAP_MAIN_PLANE: u32 = 1;
