//! Phosphor inside Vulkan games: a layer between the game and the driver. On every present it copies the finished frame,
//! runs the filter's two passes and hands the picture on (`pass`). It loads only into games added in the app, which lists
//! them in a settings file for the Vulkan loader.
#![cfg(windows)]

mod pass;
mod vk;

use std::collections::BTreeMap;
use std::ffi::{CStr, c_char, c_void};
use std::sync::atomic::{AtomicBool, Ordering::Relaxed};
use std::sync::{Arc, Mutex, MutexGuard, Once};

use phosphor_core::VERSION;
use phosphor_core::status::{Api, Output};
use phosphor_win::game::game;
use phosphor_win::places::{anti_cheat, exe_path};
use phosphor_win::{guard, log};
use windows::Win32::System::LibraryLoader::GetModuleHandleW;
use windows::core::w;

use pass::{Drawn, Pass, Swapchain};

struct Instance {
    handle: vk::Instance,
    next: vk::GetInstanceProcAddr,
    destroy: Option<vk::DestroyInstance>,
    functions: Option<vk::InstanceFunctions>,
}

/// The next layer's or the driver's functions behind the ones answered here.
struct Next {
    get: vk::GetDeviceProcAddr,
    destroy_device: Option<vk::DestroyDevice>,
    get_queue: Option<vk::GetDeviceQueue>,
    get_queue2: Option<vk::GetDeviceQueue2>,
    create_swapchain: Option<vk::CreateSwapchain>,
    destroy_swapchain: Option<vk::DestroySwapchain>,
    present: Option<vk::QueuePresent>,
}

struct Device {
    next: Next,
    /// `None` for a device that can't show pictures.
    pass: Option<Pass>,
    /// The family of every queue the game got.
    queues: Mutex<BTreeMap<vk::Queue, u32>>,
    swapchains: Mutex<BTreeMap<vk::SwapchainKHR, Arc<Mutex<Swapchain>>>>,
}

// By the first word of their handles, which the loader also gives to everything made from them. Never freed: a game can
// still present on another thread while it exits.
static INSTANCES: Mutex<BTreeMap<usize, Arc<Instance>>> = Mutex::new(BTreeMap::new());
static DEVICES: Mutex<BTreeMap<usize, Arc<Device>>> = Mutex::new(BTreeMap::new());

fn lock<T>(m: &Mutex<T>) -> MutexGuard<'_, T> {
    m.lock().unwrap_or_else(|e| e.into_inner())
}
fn find<T>(all: &Mutex<BTreeMap<usize, Arc<T>>>, key: usize) -> Option<Arc<T>> {
    lock(all).get(&key).cloned()
}
/// # Safety
/// `handle` is an instance, device, physical device, queue or command buffer.
unsafe fn key(handle: usize) -> usize {
    // SAFETY: these start with the loader's dispatch pointer.
    unsafe { *(handle as *const usize) }
}

/// Set when Phosphor leaves this process alone.
static ASIDE: AtomicBool = AtomicBool::new(false);

/// Asked when the game starts and when it makes a swap chain: a helper process of the game that was started, or a game
/// the installed Phosphor is in as well.
fn stands_aside() -> bool {
    if ASIDE.load(Relaxed) {
        return true;
    }
    let installed = [w!("phosphor_layer.dll"), w!("phosphor_dx.dll")];
    // SAFETY: only asks whether a module is loaded.
    if installed.into_iter().any(|dll| unsafe { GetModuleHandleW(dll) }.is_ok()) {
        ASIDE.store(true, Relaxed);
        log!("Phosphor {VERSION}: the installed Phosphor is in this game too, so this one stands aside.");
        return true;
    }
    static LOOKED: Once = Once::new();
    LOOKED.call_once(|| {
        if let Some(what) = anti_cheat(&exe_path()) {
            ASIDE.store(true, Relaxed);
            log!("Phosphor {VERSION}: this game has anti-cheat ({what}), so the filter stays out.");
        }
    });
    ASIDE.load(Relaxed)
}

/// The loader's note of this kind for a layer.
/// # Safety
/// `next` is the chain of a create structure the loader made, which is the layer's to change.
unsafe fn loader_note(mut next: *const c_void, s_type: i32, function: i32) -> Option<*mut vk::LayerCreateInfo> {
    // SAFETY: every structure in a chain starts with its type and the next one; the type is checked before the rest is read.
    unsafe {
        while let Some(base) = next.cast::<vk::Base>().as_ref() {
            let note = next.cast_mut().cast::<vk::LayerCreateInfo>();
            if base.s_type == s_type && (*note).function == function {
                return Some(note);
            }
            next = base.next;
        }
    }
    None
}

/// `None` as a function pointer type is a null pointer, so both sides of the cast have the same form.
macro_rules! cast {
    ($f:expr => $to:ty) => {
        std::mem::transmute::<vk::VoidFunction, Option<$to>>($f)
    };
}

unsafe extern "system" fn create_instance(info: *const vk::Base, alloc: vk::Alloc, out: *mut vk::Instance) -> vk::Result {
    // SAFETY: the loader calls this with a valid structure and room for the instance; `cast!` gives the functions the types
    // Vulkan declares for their names.
    unsafe {
        let Some(note) = loader_note((*info).next, vk::STRUCTURE_TYPE_LOADER_INSTANCE_CREATE_INFO, vk::LAYER_LINK_INFO) else {
            return vk::ERROR_INITIALIZATION_FAILED;
        };
        let link = (*note).u.link;
        let next = (*link).get_instance_proc_addr;
        (*note).u.link = (*link).next;
        let Some(create) = cast!(next(vk::Instance(0), c"vkCreateInstance".as_ptr()) => vk::CreateInstance) else {
            return vk::ERROR_INITIALIZATION_FAILED;
        };
        let r = create(info, alloc, out);
        if r != vk::SUCCESS {
            return r;
        }
        let handle = *out;
        guard("Vulkan instance", (), || {
            let instance = Instance {
                handle,
                next,
                destroy: cast!(next(handle, c"vkDestroyInstance".as_ptr()) => vk::DestroyInstance),
                functions: vk::InstanceFunctions::load(|name| next(handle, name)),
            };
            lock(&INSTANCES).insert(key(handle.0), Arc::new(instance));
            if !stands_aside() {
                game(); // reads the settings
            }
        });
        r
    }
}

unsafe extern "system" fn destroy_instance(instance: vk::Instance, alloc: vk::Alloc) {
    if instance.0 == 0 {
        return;
    }
    // SAFETY: the game's own call, with its own arguments.
    unsafe {
        let gone = lock(&INSTANCES).remove(&key(instance.0));
        if let Some(destroy) = gone.and_then(|i| i.destroy) {
            destroy(instance, alloc);
        }
    }
}

unsafe extern "system" fn create_device(
    physical: vk::PhysicalDevice,
    info: *const vk::Base,
    alloc: vk::Alloc,
    out: *mut vk::Device,
) -> vk::Result {
    // SAFETY: as in `create_instance`.
    unsafe {
        let note = |function| loader_note((*info).next, vk::STRUCTURE_TYPE_LOADER_DEVICE_CREATE_INFO, function);
        let (Some(instance), Some(link_note)) = (find(&INSTANCES, key(physical.0)), note(vk::LAYER_LINK_INFO)) else {
            return vk::ERROR_INITIALIZATION_FAILED;
        };
        let set_loader_data = note(vk::LOADER_DATA_CALLBACK).and_then(|n| (*n).u.set_device_loader_data);
        let link = (*link_note).u.link;
        let create = ((*link).get_instance_proc_addr)(instance.handle, c"vkCreateDevice".as_ptr());
        let (Some(create), Some(get)) = (cast!(create => vk::CreateDevice), (*link).get_device_proc_addr) else {
            return vk::ERROR_INITIALIZATION_FAILED;
        };
        (*link_note).u.link = (*link).next;
        let r = create(physical, info, alloc, out);
        if r != vk::SUCCESS {
            return r;
        }
        let handle = *out;
        guard("Vulkan device", (), || {
            let next = Next {
                get,
                destroy_device: cast!(get(handle, c"vkDestroyDevice".as_ptr()) => vk::DestroyDevice),
                get_queue: cast!(get(handle, c"vkGetDeviceQueue".as_ptr()) => vk::GetDeviceQueue),
                get_queue2: cast!(get(handle, c"vkGetDeviceQueue2".as_ptr()) => vk::GetDeviceQueue2),
                create_swapchain: cast!(get(handle, c"vkCreateSwapchainKHR".as_ptr()) => vk::CreateSwapchain),
                destroy_swapchain: cast!(get(handle, c"vkDestroySwapchainKHR".as_ptr()) => vk::DestroySwapchain),
                present: cast!(get(handle, c"vkQueuePresentKHR".as_ptr()) => vk::QueuePresent),
            };
            let pass = instance.functions.zip(vk::DeviceFunctions::load(|name| get(handle, name)));
            let device = Device {
                next,
                pass: pass.map(|(instance, vk)| Pass::new(instance, vk, physical, handle, set_loader_data)),
                queues: Mutex::default(),
                swapchains: Mutex::default(),
            };
            lock(&DEVICES).insert(key(handle.0), Arc::new(device));
        });
        r
    }
}

unsafe extern "system" fn destroy_device(device: vk::Device, alloc: vk::Alloc) {
    if device.0 == 0 {
        return;
    }
    // SAFETY: the game's own call. It uses the device no more, so everything made on it can go first.
    unsafe {
        let gone = lock(&DEVICES).remove(&key(device.0));
        let Some(d) = gone else { return };
        guard("Vulkan device end", (), || {
            if let Some(pass) = &d.pass {
                pass.free(std::mem::take(&mut *lock(&d.swapchains)).into_values());
            }
        });
        if let Some(destroy) = d.next.destroy_device {
            destroy(device, alloc);
        }
    }
}

unsafe extern "system" fn get_device_queue(device: vk::Device, family: u32, index: u32, out: *mut vk::Queue) {
    // SAFETY: the game's own call, with its own arguments.
    unsafe {
        let Some(d) = find(&DEVICES, key(device.0)) else { return };
        if let Some(get) = d.next.get_queue {
            get(device, family, index, out);
            lock(&d.queues).insert(*out, family);
        }
    }
}

unsafe extern "system" fn get_device_queue2(device: vk::Device, info: *const vk::DeviceQueueInfo2, out: *mut vk::Queue) {
    // SAFETY: the game's own call, with its own arguments.
    unsafe {
        let Some(d) = find(&DEVICES, key(device.0)) else { return };
        if let Some(get) = d.next.get_queue2 {
            get(device, info, out);
            lock(&d.queues).insert(*out, (*info).family);
        }
    }
}

unsafe extern "system" fn create_swapchain(
    device: vk::Device,
    info: *const vk::SwapchainCreateInfoKHR,
    alloc: vk::Alloc,
    out: *mut vk::SwapchainKHR,
) -> vk::Result {
    // SAFETY: the game's own call; `info` and `out` are valid for it.
    unsafe {
        let Some(d) = find(&DEVICES, key(device.0)) else { return vk::ERROR_DEVICE_LOST };
        let Some(create) = d.next.create_swapchain else { return vk::ERROR_INITIALIZATION_FAILED };
        let plan = d.pass.as_ref().filter(|_| !guard("Vulkan start", true, stands_aside));
        let Some(mut s) = plan.and_then(|pass| guard("Vulkan swap chain", None, || Some(pass.plan(&*info)))) else {
            return create(device, info, alloc, out);
        };
        let mut wanted = *info;
        if s.usable {
            wanted.usage |= vk::IMAGE_USAGE_TRANSFER_SRC_BIT | vk::IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
        }
        let mut r = create(device, &wanted, alloc, out);
        if r != vk::SUCCESS && s.usable && wanted.old_swapchain.0 == 0 {
            // The game's own request, unfiltered. Not possible with an old swap chain: the failed call retired it.
            s.usable = false;
            r = create(device, info, alloc, out);
        }
        if r == vk::SUCCESS {
            lock(&d.swapchains).insert(*out, Arc::new(Mutex::new(s)));
        }
        r
    }
}

unsafe extern "system" fn destroy_swapchain(device: vk::Device, swapchain: vk::SwapchainKHR, alloc: vk::Alloc) {
    // SAFETY: the game's own call, with its own arguments.
    unsafe {
        let Some(d) = find(&DEVICES, key(device.0)) else { return };
        guard("Vulkan swap chain end", (), || {
            let gone = lock(&d.swapchains).remove(&swapchain);
            if let (Some(pass), Some(s)) = (&d.pass, gone) {
                pass.retire(&mut lock(&s));
            }
        });
        if let Some(destroy) = d.next.destroy_swapchain {
            destroy(device, swapchain, alloc);
        }
    }
}

unsafe extern "system" fn queue_present(queue: vk::Queue, info: *const vk::PresentInfoKHR) -> vk::Result {
    // SAFETY: the game's own call; `info` is valid for it.
    unsafe {
        let Some(d) = find(&DEVICES, key(queue.0)) else { return vk::ERROR_DEVICE_LOST };
        let Some(present) = d.next.present else { return vk::ERROR_DEVICE_LOST };
        if ASIDE.load(Relaxed) {
            return present(queue, info);
        }
        let drawn = guard("Vulkan present", None, || d.filter(queue, &*info));
        guard("Vulkan status", (), || {
            if let Some(drawn) = &drawn {
                if drawn.probes {
                    game().probe_started("Vulkan");
                }
                game().set_output(Output::Filtered);
            }
            game().after_frame(drawn.is_some(), drawn.as_ref().and_then(|d| d.gpu_ms));
        });
        match &drawn {
            // The filter waited for what the game's present waits for.
            Some(Drawn { done, .. }) => present(queue, &vk::PresentInfoKHR { wait_count: 1, waits: done, ..*info }),
            None => present(queue, info),
        }
    }
}

impl Device {
    /// Filters the frame about to be presented. `None`: the game's frame passes through as it is.
    /// # Safety
    /// `info` comes from the game's present on `queue`.
    unsafe fn filter(&self, queue: vk::Queue, info: &vk::PresentInfoKHR) -> Option<Drawn> {
        game().before_frame(Api::Vulkan);
        let pass = self.pass.as_ref()?;
        pass.collect_retired();
        if !game().enabled() || info.swapchain_count != 1 {
            return None;
        }
        // SAFETY: both have one entry per swap chain.
        let (handle, index) = unsafe { (*info.swapchains, *info.image_indices) };
        let swapchain = lock(&self.swapchains).get(&handle).cloned();
        let family = lock(&self.queues).get(&queue).copied().filter(|f| pass.has_graphics(*f));
        let mut s = swapchain.as_ref().map(|s| lock(s));
        if let Some(s) = &mut s
            && s.failed
            && s.retry.ready()
        {
            // Start over: the old objects are freed once idle, and new ones are made below.
            pass.retire(s);
            s.failed = false;
        }
        match (s, family) {
            (Some(mut s), Some(family)) if s.usable && !s.failed => {
                // SAFETY: the image is one the game acquired from this swap chain and is done with.
                unsafe { pass.run(&mut s, handle, queue, family, index as usize, info) }
            }
            (s, _) => {
                static LOGGED: AtomicBool = AtomicBool::new(false);
                if (s.is_none() || family.is_none()) && !LOGGED.swap(true, Relaxed) {
                    if s.is_none() {
                        log!("Vulkan: a present went to a swapchain made before Phosphor loaded; it passes through.");
                    } else {
                        log!("Vulkan: a present came from a queue without graphics; it passes through.");
                    }
                }
                if s.is_some() {
                    game().set_output(Output::NotSupported); // HDR, an unusual format, or a pass that failed
                }
                None
            }
        }
    }
}

macro_rules! erase {
    ($f:ident as $t:ty) => {{
        let f: $t = $f;
        // SAFETY: only the type changes; whoever asked for the function by name knows the real one.
        Some(unsafe { std::mem::transmute::<$t, unsafe extern "system" fn()>(f) })
    }};
}

fn instance_hook(name: &CStr) -> vk::VoidFunction {
    match name.to_bytes() {
        b"vkGetInstanceProcAddr" => erase!(get_instance_proc_addr as vk::GetInstanceProcAddr),
        b"vkCreateInstance" => erase!(create_instance as vk::CreateInstance),
        b"vkDestroyInstance" => erase!(destroy_instance as vk::DestroyInstance),
        b"vkCreateDevice" => erase!(create_device as vk::CreateDevice),
        _ => device_hook(name),
    }
}

fn device_hook(name: &CStr) -> vk::VoidFunction {
    match name.to_bytes() {
        b"vkGetDeviceProcAddr" => erase!(get_device_proc_addr as vk::GetDeviceProcAddr),
        b"vkDestroyDevice" => erase!(destroy_device as vk::DestroyDevice),
        b"vkGetDeviceQueue" => erase!(get_device_queue as vk::GetDeviceQueue),
        b"vkGetDeviceQueue2" => erase!(get_device_queue2 as vk::GetDeviceQueue2),
        b"vkCreateSwapchainKHR" => erase!(create_swapchain as vk::CreateSwapchain),
        b"vkDestroySwapchainKHR" => erase!(destroy_swapchain as vk::DestroySwapchain),
        b"vkQueuePresentKHR" => erase!(queue_present as vk::QueuePresent),
        _ => None,
    }
}

unsafe extern "system" fn get_device_proc_addr(device: vk::Device, name: *const c_char) -> vk::VoidFunction {
    if name.is_null() {
        return None;
    }
    // SAFETY: Vulkan's names end with a zero.
    unsafe {
        let hook = device_hook(CStr::from_ptr(name));
        if device.0 == 0 {
            return hook;
        }
        let Some(d) = find(&DEVICES, key(device.0)) else { return hook };
        // A function this device doesn't have stays missing: games ask to find out.
        (d.next.get)(device, name).map(|next| hook.unwrap_or(next))
    }
}

unsafe extern "system" fn get_instance_proc_addr(instance: vk::Instance, name: *const c_char) -> vk::VoidFunction {
    if name.is_null() {
        return None;
    }
    // SAFETY: Vulkan's names end with a zero.
    unsafe {
        let hook = instance_hook(CStr::from_ptr(name));
        if hook.is_some() || instance.0 == 0 {
            return hook;
        }
        find(&INSTANCES, key(instance.0)).and_then(|i| (i.next)(instance, name))
    }
}

/// How the Vulkan loader starts a layer.
/// # Safety
/// Called by the loader.
#[unsafe(no_mangle)]
pub unsafe extern "system" fn vkNegotiateLoaderLayerInterfaceVersion(v: *mut vk::NegotiateLayerInterface) -> vk::Result {
    // SAFETY: null, or the loader's structure.
    match unsafe { v.as_mut() } {
        Some(v) if v.s_type == vk::LAYER_NEGOTIATE_INTERFACE_STRUCT && v.version >= 2 => {
            v.get_instance_proc_addr = Some(get_instance_proc_addr);
            v.get_device_proc_addr = Some(get_device_proc_addr);
            v.get_physical_device_proc_addr = None;
            v.version = 2;
            vk::SUCCESS
        }
        _ => vk::ERROR_INITIALIZATION_FAILED,
    }
}

/// # Safety
/// As in Vulkan.
#[unsafe(no_mangle)]
pub unsafe extern "system" fn vkGetInstanceProcAddr(instance: vk::Instance, name: *const c_char) -> vk::VoidFunction {
    // SAFETY: passed on as it came.
    unsafe { get_instance_proc_addr(instance, name) }
}

/// # Safety
/// As in Vulkan.
#[unsafe(no_mangle)]
pub unsafe extern "system" fn vkGetDeviceProcAddr(device: vk::Device, name: *const c_char) -> vk::VoidFunction {
    // SAFETY: passed on as it came.
    unsafe { get_device_proc_addr(device, name) }
}
