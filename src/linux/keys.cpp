#include "keys.h"

#include <dlfcn.h>
#include <linux/input-event-codes.h>
#include <unistd.h>
#include <wayland-client-core.h>
#include <xcb/xcb.h>

#include <bitset>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <mutex>

// libwayland-client's functions as pointers under other names, so the calls in wayland-client-protocol.h use them.
#define WL_FUNCTIONS(X) X(wl_proxy_marshal_flags) X(wl_proxy_add_listener) X(wl_proxy_destroy) X(wl_proxy_get_version) \
    X(wl_proxy_set_user_data) X(wl_proxy_get_user_data) X(wl_proxy_create_wrapper) X(wl_proxy_wrapper_destroy)         \
    X(wl_proxy_set_queue) X(wl_display_create_queue) X(wl_event_queue_destroy) X(wl_display_roundtrip_queue)           \
    X(wl_display_dispatch_queue_pending) X(wl_display_flush)
#define WL_INTERFACES(X) X(wl_registry_interface) X(wl_seat_interface) X(wl_keyboard_interface)
#define DECLARE(fn) static decltype(&::fn) p_##fn;
WL_FUNCTIONS(DECLARE)
#undef DECLARE
#define wl_proxy_marshal_flags p_wl_proxy_marshal_flags
#define wl_proxy_add_listener p_wl_proxy_add_listener
#define wl_proxy_destroy p_wl_proxy_destroy
#define wl_proxy_get_version p_wl_proxy_get_version
#define wl_proxy_set_user_data p_wl_proxy_set_user_data
#define wl_proxy_get_user_data p_wl_proxy_get_user_data
#define wl_registry_interface (*p_wl_registry_interface)
#define wl_seat_interface (*p_wl_seat_interface)
#define wl_keyboard_interface (*p_wl_keyboard_interface)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wparentheses"
#include <wayland-client-protocol.h>
#pragma GCC diagnostic pop
#undef wl_registry_interface
#undef wl_seat_interface
#undef wl_keyboard_interface
const wl_interface *p_wl_registry_interface, *p_wl_seat_interface, *p_wl_keyboard_interface;

namespace phosphor::keys {
namespace {

std::mutex gMutex;   // windows come and go on other threads than the one that presents
std::bitset<256> gDown;   // by Linux key code
std::chrono::steady_clock::time_point gLastRead;
constexpr auto kReadEvery = std::chrono::milliseconds(15);   // X11 asks the server each time: about 65 times a second

// ---------------------------------------------------------------- X11

#define XCB_FUNCTIONS(X) X(xcb_connect) X(xcb_disconnect) X(xcb_connection_has_error) X(xcb_query_keymap)      \
    X(xcb_query_keymap_reply) X(xcb_get_input_focus) X(xcb_get_input_focus_reply) X(xcb_query_tree)            \
    X(xcb_query_tree_reply)
struct Xcb {
#define DECLARE(fn) decltype(&::fn) fn;
    XCB_FUNCTIONS(DECLARE)
#undef DECLARE
    bool tried = false, ok = false;
    xcb_connection_t* connection = nullptr;
    xcb_window_t window = 0;

    bool Connect() {
        if (!tried) {
            tried = true;
            void* lib = dlopen("libxcb.so.1", RTLD_NOW | RTLD_LOCAL);
            ok = lib != nullptr;
#define LOAD(fn) if (ok) ok = (fn = (decltype(fn))dlsym(lib, #fn)) != nullptr;
            XCB_FUNCTIONS(LOAD)
#undef LOAD
            if (ok) {
                connection = xcb_connect(nullptr, nullptr);
                ok = !xcb_connection_has_error(connection);
                if (!ok) xcb_disconnect(connection);
            }
        }
        return ok;
    }

    void Read() {
        // Errors come back in the reply here (Xlib would end the game with its default error handler).
        xcb_query_keymap_reply_t* r = xcb_query_keymap_reply(connection, xcb_query_keymap(connection), nullptr);
        gDown.reset();
        if (!r) return;
        for (unsigned code = 8; code < 256; ++code)   // X key codes are the Linux ones plus 8
            if (r->keys[code / 8] & (1u << (code % 8))) gDown.set(code - 8);
        std::free(r);
    }

    // The window's ancestor just below the desktop: the frame a window manager put around it, or itself. 0 when the
    // window is gone or is the desktop.
    xcb_window_t Outermost(xcb_window_t w) {
        for (int depth = 0; depth < 32 && w; ++depth) {
            xcb_query_tree_reply_t* r = xcb_query_tree_reply(connection, xcb_query_tree(connection, w), nullptr);
            if (!r) return 0;
            const xcb_window_t parent = r->parent, root = r->root;
            std::free(r);
            if (parent == root) return w;
            w = parent;
        }
        return 0;
    }

    bool HasFocus() {
        xcb_get_input_focus_reply_t* r = xcb_get_input_focus_reply(connection, xcb_get_input_focus(connection), nullptr);
        if (!r) return false;
        const xcb_window_t focus = r->focus;
        std::free(r);
        if (focus == XCB_INPUT_FOCUS_NONE) return false;
        if (focus == XCB_INPUT_FOCUS_POINTER_ROOT) return true;   // no window manager: no window ever has the focus
        const xcb_window_t top = Outermost(focus);
        return top != 0 && top == Outermost(window);
    }
} gXcb;

// ---------------------------------------------------------------- Wayland

struct Wayland {
    bool tried = false, ok = false;
    wl_display* display = nullptr;
    wl_event_queue* queue = nullptr;
    wl_registry* registry = nullptr;
    wl_seat* seat = nullptr;
    wl_keyboard* keyboard = nullptr;
    bool focused = false;

    bool Load() {
        if (tried) return ok;
        tried = true;
        void* lib = dlopen("libwayland-client.so.0", RTLD_NOW | RTLD_LOCAL);
        ok = lib != nullptr;
#define LOAD(fn) if (ok) ok = (p_##fn = (decltype(p_##fn))dlsym(lib, #fn)) != nullptr;
        WL_FUNCTIONS(LOAD)
        WL_INTERFACES(LOAD)
#undef LOAD
        return ok;
    }

    void Open(wl_display* d);
    void Close() {
        if (keyboard) wl_keyboard_destroy(keyboard);
        if (seat) wl_seat_destroy(seat);
        if (registry) wl_registry_destroy(registry);
        if (queue) p_wl_event_queue_destroy(queue);
        display = nullptr; queue = nullptr; registry = nullptr; seat = nullptr; keyboard = nullptr;
        focused = false;
        gDown.reset();
    }
} gWayland;

const wl_keyboard_listener kKeyboardListener = {
    .keymap = [](void*, wl_keyboard*, uint32_t, int32_t fd, uint32_t) { close(fd); },
    .enter = [](void*, wl_keyboard*, uint32_t, wl_surface*, wl_array* held) {
        gWayland.focused = true;
        gDown.reset();
        const auto* codes = (const uint32_t*)held->data;
        for (size_t i = 0; i < held->size / sizeof(uint32_t); ++i)
            if (codes[i] < gDown.size()) gDown.set(codes[i]);
    },
    .leave = [](void*, wl_keyboard*, uint32_t, wl_surface*) {
        gWayland.focused = false;
        gDown.reset();
    },
    .key = [](void*, wl_keyboard*, uint32_t, uint32_t, uint32_t code, uint32_t state) {
        if (code < gDown.size()) gDown.set(code, state != WL_KEYBOARD_KEY_STATE_RELEASED);
    },
    .modifiers = [](void*, wl_keyboard*, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t) {},
    .repeat_info = [](void*, wl_keyboard*, int32_t, int32_t) {},
};

const wl_seat_listener kSeatListener = {
    .capabilities = [](void*, wl_seat* seat, uint32_t caps) {
        const bool has = (caps & WL_SEAT_CAPABILITY_KEYBOARD) != 0;
        if (has && !gWayland.keyboard) {
            gWayland.keyboard = wl_seat_get_keyboard(seat);
            wl_keyboard_add_listener(gWayland.keyboard, &kKeyboardListener, nullptr);
        } else if (!has && gWayland.keyboard) {   // unplugged
            wl_keyboard_destroy(gWayland.keyboard);
            gWayland.keyboard = nullptr;
            gWayland.focused = false;
            gDown.reset();
        }
    },
    .name = [](void*, wl_seat*, const char*) {},
};

const wl_registry_listener kRegistryListener = {
    .global = [](void*, wl_registry* registry, uint32_t name, const char* interface, uint32_t version) {
        if (gWayland.seat || std::strcmp(interface, "wl_seat") != 0) return;
        gWayland.seat = (wl_seat*)wl_registry_bind(registry, name, p_wl_seat_interface, version < 5 ? version : 5);
        wl_seat_add_listener(gWayland.seat, &kSeatListener, nullptr);
    },
    .global_remove = [](void*, wl_registry*, uint32_t) {},
};

void Wayland::Open(wl_display* d) {
    if (display == d || !Load()) return;
    Close();
    display = d;
    queue = p_wl_display_create_queue(d);
    auto* wrapper = (wl_display*)p_wl_proxy_create_wrapper(d);
    if (!queue || !wrapper) return Close();
    // Objects made through the wrapper report to our queue, so the game never sees their events.
    p_wl_proxy_set_queue((wl_proxy*)wrapper, queue);
    registry = wl_display_get_registry(wrapper);
    p_wl_proxy_wrapper_destroy(wrapper);
    wl_registry_add_listener(registry, &kRegistryListener, nullptr);
    p_wl_display_roundtrip_queue(d, queue);   // the seat
    p_wl_display_roundtrip_queue(d, queue);   // its keyboard
}

}  // namespace

// ---------------------------------------------------------------- both

void UseX11(uint32_t window) {
    std::lock_guard<std::mutex> lock(gMutex);
    if (gWayland.display) gWayland.Close();
    if (gXcb.Connect()) gXcb.window = window;
}

void UseWayland(wl_display* display) {
    std::lock_guard<std::mutex> lock(gMutex);
    gXcb.window = 0;
    gWayland.Open(display);
}

void ForgetX11(uint32_t window, uint32_t next) {
    std::lock_guard<std::mutex> lock(gMutex);
    if (gXcb.window == window) gXcb.window = next;
}

void ForgetWayland(wl_display* display) {
    std::lock_guard<std::mutex> lock(gMutex);
    if (gWayland.display == display && display) gWayland.Close();   // the game may close its connection next
}

bool Refresh() {
    std::lock_guard<std::mutex> lock(gMutex);
    const auto now = std::chrono::steady_clock::now();
    if (now - gLastRead < kReadEvery) return false;
    gLastRead = now;
    if (gXcb.window) {
        gXcb.Read();
    } else if (gWayland.display) {
        p_wl_display_dispatch_queue_pending(gWayland.display, gWayland.queue);   // events the game's reads brought in
        p_wl_display_flush(gWayland.display);
    } else {
        gDown.reset();
    }
    return true;
}

bool Down(unsigned vk) {
    std::lock_guard<std::mutex> lock(gMutex);
    const unsigned left = EvdevCode(vk), right = EvdevCode(vk, true);
    return (left && gDown[left]) || (right && gDown[right]);
}

bool GameHasFocus() {
    std::lock_guard<std::mutex> lock(gMutex);
    return gXcb.window ? gXcb.HasFocus() : gWayland.focused;
}

unsigned EvdevCode(unsigned vk, bool right) {
    switch (vk) {
        case 0x10: return right ? KEY_RIGHTSHIFT : KEY_LEFTSHIFT;
        case 0x11: return right ? KEY_RIGHTCTRL : KEY_LEFTCTRL;
        case 0x12: return right ? KEY_RIGHTALT : KEY_LEFTALT;
        case 0x0D: return right ? KEY_KPENTER : KEY_ENTER;
        default: break;
    }
    if (right) return 0;
    if (vk >= 0x70 && vk <= 0x79) return KEY_F1 + (vk - 0x70);
    if (vk == 0x7A || vk == 0x7B) return KEY_F11 + (vk - 0x7A);
    if (vk >= 0x7C && vk <= 0x87) return KEY_F13 + (vk - 0x7C);
    if (vk >= '1' && vk <= '9') return KEY_1 + (vk - '1');
    if (vk >= 'A' && vk <= 'Z') {
        static const unsigned char letters[] = {
            KEY_A, KEY_B, KEY_C, KEY_D, KEY_E, KEY_F, KEY_G, KEY_H, KEY_I, KEY_J, KEY_K, KEY_L, KEY_M,
            KEY_N, KEY_O, KEY_P, KEY_Q, KEY_R, KEY_S, KEY_T, KEY_U, KEY_V, KEY_W, KEY_X, KEY_Y, KEY_Z};
        return letters[vk - 'A'];
    }
    static const struct { unsigned char vk, code; } others[] = {
        {'0', KEY_0}, {0x08, KEY_BACKSPACE}, {0x09, KEY_TAB}, {0x13, KEY_PAUSE}, {0x14, KEY_CAPSLOCK},
        {0x20, KEY_SPACE}, {0x21, KEY_PAGEUP}, {0x22, KEY_PAGEDOWN}, {0x23, KEY_END}, {0x24, KEY_HOME},
        {0x25, KEY_LEFT}, {0x26, KEY_UP}, {0x27, KEY_RIGHT}, {0x28, KEY_DOWN}, {0x2C, KEY_SYSRQ},
        {0x2D, KEY_INSERT}, {0x2E, KEY_DELETE}, {0x60, KEY_KP0}, {0x61, KEY_KP1}, {0x62, KEY_KP2},
        {0x63, KEY_KP3}, {0x64, KEY_KP4}, {0x65, KEY_KP5}, {0x66, KEY_KP6}, {0x67, KEY_KP7}, {0x68, KEY_KP8},
        {0x69, KEY_KP9}, {0x6A, KEY_KPASTERISK}, {0x6B, KEY_KPPLUS}, {0x6D, KEY_KPMINUS}, {0x6E, KEY_KPDOT},
        {0x6F, KEY_KPSLASH}, {0x91, KEY_SCROLLLOCK}, {0xBA, KEY_SEMICOLON}, {0xBB, KEY_EQUAL}, {0xBC, KEY_COMMA},
        {0xBD, KEY_MINUS}, {0xBE, KEY_DOT}, {0xBF, KEY_SLASH}, {0xC0, KEY_GRAVE}, {0xDB, KEY_LEFTBRACE},
        {0xDC, KEY_BACKSLASH}, {0xDD, KEY_RIGHTBRACE}, {0xDE, KEY_APOSTROPHE},
    };
    for (const auto& k : others)
        if (k.vk == vk) return k.code;
    return 0;
}

}  // namespace phosphor::keys
