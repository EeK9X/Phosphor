//! The few Vulkan declarations the layer needs, written by hand with the names and order of `vulkan_core.h` and
//! `vk_layer.h` (without `Vk` and `VK_`), for 64-bit Windows.
#![allow(clippy::upper_case_acronyms)]

use std::ffi::{c_char, c_void};
use std::ptr::null;

/// An object with a dispatch table: a pointer whose first word names the instance or device it belongs to.
macro_rules! dispatchable {
    ($($name:ident)*) => {$(
        #[derive(Clone, Copy, PartialEq, Eq, PartialOrd, Ord, Default)]
        #[repr(transparent)]
        pub struct $name(pub usize);
    )*};
}
macro_rules! objects {
    ($($name:ident)*) => {$(
        #[derive(Clone, Copy, PartialEq, Eq, PartialOrd, Ord, Default)]
        #[repr(transparent)]
        pub struct $name(pub u64);
    )*};
}
dispatchable! { Instance PhysicalDevice Device Queue CommandBuffer }
objects! {
    Buffer CommandPool DescriptorPool DescriptorSet DescriptorSetLayout DeviceMemory Fence Framebuffer Image ImageView Pipeline
    PipelineLayout QueryPool RenderPass Sampler Semaphore ShaderModule SurfaceKHR SwapchainKHR
}

pub type Result = i32;
pub type Format = i32;
pub type Flags = u32;
type Bool32 = u32;
/// The game's own memory functions, passed along unread.
pub type Alloc = *const c_void;
pub type VoidFunction = Option<unsafe extern "system" fn()>;

pub const SUCCESS: Result = 0;
pub const ERROR_INITIALIZATION_FAILED: Result = -3;
pub const ERROR_DEVICE_LOST: Result = -4;

pub const FORMAT_R8G8B8A8_UNORM: Format = 37;
pub const FORMAT_R8G8B8A8_SRGB: Format = 43;
pub const FORMAT_B8G8R8A8_UNORM: Format = 44;
pub const FORMAT_B8G8R8A8_SRGB: Format = 50;
pub const FORMAT_A8B8G8R8_UNORM_PACK32: Format = 51;
pub const FORMAT_A8B8G8R8_SRGB_PACK32: Format = 57;
pub const FORMAT_A2R10G10B10_UNORM_PACK32: Format = 58;
pub const FORMAT_A2B10G10R10_UNORM_PACK32: Format = 64;
pub const FORMAT_R16G16B16A16_SFLOAT: Format = 97;

pub const COLOR_SPACE_SRGB_NONLINEAR_KHR: i32 = 0;
pub const PRESENT_MODE_SHARED_DEMAND_REFRESH_KHR: i32 = 1000111000;
pub const PRESENT_MODE_SHARED_CONTINUOUS_REFRESH_KHR: i32 = 1000111001;

pub const QUEUE_GRAPHICS_BIT: Flags = 1;
pub const QUEUE_FAMILY_IGNORED: u32 = u32::MAX;
pub const SUBPASS_EXTERNAL: u32 = u32::MAX;
pub const WHOLE_SIZE: u64 = u64::MAX;

pub const FORMAT_FEATURE_COLOR_ATTACHMENT_BIT: Flags = 0x80;
pub const FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT: Flags = 0x1000;
pub const FORMAT_FEATURE_TRANSFER_SRC_BIT: Flags = 0x4000;
pub const FORMAT_FEATURE_TRANSFER_DST_BIT: Flags = 0x8000;

pub const IMAGE_USAGE_TRANSFER_SRC_BIT: Flags = 1;
pub const IMAGE_USAGE_TRANSFER_DST_BIT: Flags = 2;
pub const IMAGE_USAGE_SAMPLED_BIT: Flags = 4;
pub const IMAGE_USAGE_COLOR_ATTACHMENT_BIT: Flags = 16;
pub const BUFFER_USAGE_TRANSFER_DST_BIT: Flags = 2;
pub const IMAGE_ASPECT_COLOR_BIT: Flags = 1;
pub const IMAGE_TYPE_2D: i32 = 1;
pub const IMAGE_VIEW_TYPE_2D: i32 = 1;
pub const SAMPLE_COUNT_1_BIT: Flags = 1;

pub const IMAGE_LAYOUT_UNDEFINED: i32 = 0;
pub const IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL: i32 = 2;
pub const IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL: i32 = 5;
pub const IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL: i32 = 6;
pub const IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL: i32 = 7;
pub const IMAGE_LAYOUT_PRESENT_SRC_KHR: i32 = 1000001002;

pub const MEMORY_PROPERTY_DEVICE_LOCAL_BIT: Flags = 1;
pub const MEMORY_PROPERTY_HOST_VISIBLE_BIT: Flags = 2;
pub const MEMORY_PROPERTY_HOST_COHERENT_BIT: Flags = 4;

pub const ACCESS_SHADER_READ_BIT: Flags = 0x20;
pub const ACCESS_COLOR_ATTACHMENT_WRITE_BIT: Flags = 0x100;
pub const ACCESS_TRANSFER_READ_BIT: Flags = 0x800;
pub const ACCESS_TRANSFER_WRITE_BIT: Flags = 0x1000;
pub const ACCESS_HOST_READ_BIT: Flags = 0x2000;

pub const PIPELINE_STAGE_TOP_OF_PIPE_BIT: Flags = 1;
pub const PIPELINE_STAGE_FRAGMENT_SHADER_BIT: Flags = 0x80;
pub const PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT: Flags = 0x400;
pub const PIPELINE_STAGE_TRANSFER_BIT: Flags = 0x1000;
pub const PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT: Flags = 0x2000;
pub const PIPELINE_STAGE_HOST_BIT: Flags = 0x4000;
pub const PIPELINE_STAGE_ALL_COMMANDS_BIT: Flags = 0x10000;

pub const ATTACHMENT_LOAD_OP_DONT_CARE: i32 = 2;
pub const ATTACHMENT_STORE_OP_STORE: i32 = 0;
pub const ATTACHMENT_STORE_OP_DONT_CARE: i32 = 1;
pub const PIPELINE_BIND_POINT_GRAPHICS: i32 = 0;
pub const SUBPASS_CONTENTS_INLINE: i32 = 0;
pub const SHADER_STAGE_VERTEX_BIT: Flags = 1;
pub const SHADER_STAGE_FRAGMENT_BIT: Flags = 16;
pub const PRIMITIVE_TOPOLOGY_TRIANGLE_LIST: i32 = 3;
pub const DYNAMIC_STATE_VIEWPORT: i32 = 0;
pub const DYNAMIC_STATE_SCISSOR: i32 = 1;
pub const DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER: i32 = 1;
pub const FILTER_LINEAR: i32 = 1;
pub const SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE: i32 = 2;
pub const QUERY_TYPE_TIMESTAMP: i32 = 2;
pub const QUERY_RESULT_64_BIT: Flags = 1;
pub const COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT: Flags = 2;
pub const COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT: Flags = 1;
pub const FENCE_CREATE_SIGNALED_BIT: Flags = 1;

pub const STRUCTURE_TYPE_LOADER_INSTANCE_CREATE_INFO: i32 = 47;
pub const STRUCTURE_TYPE_LOADER_DEVICE_CREATE_INFO: i32 = 48;
pub const LAYER_LINK_INFO: i32 = 0;
pub const LOADER_DATA_CALLBACK: i32 = 1;
pub const LAYER_NEGOTIATE_INTERFACE_STRUCT: i32 = 1;

macro_rules! structs {
    ($($name:ident { $($field:ident: $t:ty),* $(,)? })*) => {$(
        #[derive(Clone, Copy, Default)]
        #[repr(C)]
        pub struct $name { $(pub $field: $t),* }
    )*};
}

structs! {
    Extent2D { width: u32, height: u32 }
    Extent3D { width: u32, height: u32, depth: u32 }
    Offset3D { x: i32, y: i32, z: i32 }
    Rect2D { offset: [i32; 2], extent: Extent2D }
    Viewport { x: f32, y: f32, width: f32, height: f32, min_depth: f32, max_depth: f32 }

    FormatProperties { linear: Flags, optimal: Flags, buffer: Flags }
    MemoryType { property_flags: Flags, heap_index: u32 }
    MemoryHeap { size: u64, flags: Flags }
    PhysicalDeviceMemoryProperties { type_count: u32, types: [MemoryType; 32], heap_count: u32, heaps: [MemoryHeap; 16] }
    QueueFamilyProperties { queue_flags: Flags, queue_count: u32, timestamp_valid_bits: u32, granularity: Extent3D }
    MemoryRequirements { size: u64, alignment: u64, memory_type_bits: u32 }
    SurfaceCapabilitiesKHR {
        min_image_count: u32, max_image_count: u32, current_extent: Extent2D, min_image_extent: Extent2D,
        max_image_extent: Extent2D, max_image_array_layers: u32, supported_transforms: Flags, current_transform: Flags,
        supported_composite_alpha: Flags, supported_usage: Flags,
    }

    ImageSubresourceRange { aspect: Flags, base_mip: u32, mips: u32, base_layer: u32, layers: u32 }
    ImageSubresourceLayers { aspect: Flags, mip: u32, base_layer: u32, layers: u32 }
    ImageCopy {
        src: ImageSubresourceLayers, src_offset: Offset3D, dst: ImageSubresourceLayers, dst_offset: Offset3D, extent: Extent3D,
    }
    BufferImageCopy {
        buffer_offset: u64, row_length: u32, image_height: u32, image: ImageSubresourceLayers, offset: Offset3D, extent: Extent3D,
    }

    DescriptorSetLayoutBinding {
        binding: u32, descriptor_type: i32, count: u32, stages: Flags, immutable_samplers: *const Sampler,
    }
    DescriptorPoolSize { descriptor_type: i32, count: u32 }
    DescriptorImageInfo { sampler: Sampler, view: ImageView, layout: i32 }
    PushConstantRange { stages: Flags, offset: u32, size: u32 }

    AttachmentDescription {
        flags: Flags, format: Format, samples: Flags, load_op: i32, store_op: i32, stencil_load_op: i32, stencil_store_op: i32,
        initial_layout: i32, final_layout: i32,
    }
    AttachmentReference { attachment: u32, layout: i32 }
    SubpassDescription {
        flags: Flags, bind_point: i32, input_count: u32, inputs: *const AttachmentReference, color_count: u32,
        colors: *const AttachmentReference, resolves: *const AttachmentReference, depth: *const AttachmentReference,
        preserve_count: u32, preserves: *const u32,
    }
    SubpassDependency {
        src_subpass: u32, dst_subpass: u32, src_stages: Flags, dst_stages: Flags, src_access: Flags, dst_access: Flags,
        flags: Flags,
    }
    PipelineColorBlendAttachmentState {
        blend_enable: Bool32, src_color: i32, dst_color: i32, color_op: i32, src_alpha: i32, dst_alpha: i32, alpha_op: i32,
        write_mask: Flags,
    }
}

/// Only `timestampPeriod`, deep inside the limits, is of use here.
#[derive(Clone, Copy)]
#[repr(C, align(8))]
pub struct PhysicalDeviceProperties {
    before: [u8; 720],
    pub timestamp_period: f32,
    after: [u8; 100],
}
impl Default for PhysicalDeviceProperties {
    fn default() -> Self {
        PhysicalDeviceProperties { before: [0; 720], timestamp_period: 1.0, after: [0; 100] }
    }
}

/// Structures that start with their type number and a chain of extensions.
macro_rules! infos {
    ($($name:ident = $s_type:literal { $($field:ident: $t:ty),* $(,)? })*) => {$(
        #[derive(Clone, Copy)]
        #[repr(C)]
        pub struct $name { pub s_type: i32, pub next: *const c_void, $(pub $field: $t),* }
        impl Default for $name {
            fn default() -> Self {
                Self { s_type: $s_type, next: null(), $($field: Default::default()),* }
            }
        }
    )*};
}

infos! {
    SubmitInfo = 4 {
        wait_count: u32, waits: *const Semaphore, wait_stages: *const Flags, command_count: u32, commands: *const CommandBuffer,
        signal_count: u32, signals: *const Semaphore,
    }
    MemoryAllocateInfo = 5 { size: u64, memory_type: u32 }
    FenceCreateInfo = 8 { flags: Flags }
    SemaphoreCreateInfo = 9 { flags: Flags }
    QueryPoolCreateInfo = 11 { flags: Flags, query_type: i32, count: u32, statistics: Flags }
    BufferCreateInfo = 12 {
        flags: Flags, size: u64, usage: Flags, sharing_mode: i32, family_count: u32, families: *const u32,
    }
    ImageCreateInfo = 14 {
        flags: Flags, image_type: i32, format: Format, extent: Extent3D, mips: u32, layers: u32, samples: Flags, tiling: i32,
        usage: Flags, sharing_mode: i32, family_count: u32, families: *const u32, initial_layout: i32,
    }
    ImageViewCreateInfo = 15 {
        flags: Flags, image: Image, view_type: i32, format: Format, components: [i32; 4], range: ImageSubresourceRange,
    }
    ShaderModuleCreateInfo = 16 { flags: Flags, code_size: usize, code: *const u32 }
    PipelineShaderStageCreateInfo = 18 {
        flags: Flags, stage: Flags, module: ShaderModule, name: *const c_char, specialization: *const c_void,
    }
    PipelineVertexInputStateCreateInfo = 19 {
        flags: Flags, binding_count: u32, bindings: *const c_void, attribute_count: u32, attributes: *const c_void,
    }
    PipelineInputAssemblyStateCreateInfo = 20 { flags: Flags, topology: i32, primitive_restart: Bool32 }
    PipelineViewportStateCreateInfo = 22 {
        flags: Flags, viewport_count: u32, viewports: *const Viewport, scissor_count: u32, scissors: *const Rect2D,
    }
    PipelineRasterizationStateCreateInfo = 23 {
        flags: Flags, depth_clamp: Bool32, discard: Bool32, polygon_mode: i32, cull_mode: Flags, front_face: i32,
        depth_bias: Bool32, bias_constant: f32, bias_clamp: f32, bias_slope: f32, line_width: f32,
    }
    PipelineMultisampleStateCreateInfo = 24 {
        flags: Flags, samples: Flags, sample_shading: Bool32, min_sample_shading: f32, sample_mask: *const u32,
        alpha_to_coverage: Bool32, alpha_to_one: Bool32,
    }
    PipelineColorBlendStateCreateInfo = 26 {
        flags: Flags, logic_op_enable: Bool32, logic_op: i32, attachment_count: u32,
        attachments: *const PipelineColorBlendAttachmentState, constants: [f32; 4],
    }
    PipelineDynamicStateCreateInfo = 27 { flags: Flags, count: u32, states: *const i32 }
    GraphicsPipelineCreateInfo = 28 {
        flags: Flags, stage_count: u32, stages: *const PipelineShaderStageCreateInfo,
        vertex_input: *const PipelineVertexInputStateCreateInfo, input_assembly: *const PipelineInputAssemblyStateCreateInfo,
        tessellation: *const c_void, viewport: *const PipelineViewportStateCreateInfo,
        rasterization: *const PipelineRasterizationStateCreateInfo, multisample: *const PipelineMultisampleStateCreateInfo,
        depth_stencil: *const c_void, color_blend: *const PipelineColorBlendStateCreateInfo,
        dynamic: *const PipelineDynamicStateCreateInfo, layout: PipelineLayout, render_pass: RenderPass, subpass: u32,
        base: Pipeline, base_index: i32,
    }
    PipelineLayoutCreateInfo = 30 {
        flags: Flags, set_count: u32, sets: *const DescriptorSetLayout, range_count: u32, ranges: *const PushConstantRange,
    }
    SamplerCreateInfo = 31 {
        flags: Flags, mag_filter: i32, min_filter: i32, mipmap_mode: i32, address_u: i32, address_v: i32, address_w: i32,
        lod_bias: f32, anisotropy: Bool32, max_anisotropy: f32, compare: Bool32, compare_op: i32, min_lod: f32, max_lod: f32,
        border: i32, unnormalized: Bool32,
    }
    DescriptorSetLayoutCreateInfo = 32 { flags: Flags, count: u32, bindings: *const DescriptorSetLayoutBinding }
    DescriptorPoolCreateInfo = 33 { flags: Flags, max_sets: u32, size_count: u32, sizes: *const DescriptorPoolSize }
    DescriptorSetAllocateInfo = 34 { pool: DescriptorPool, count: u32, layouts: *const DescriptorSetLayout }
    WriteDescriptorSet = 35 {
        set: DescriptorSet, binding: u32, element: u32, count: u32, descriptor_type: i32, images: *const DescriptorImageInfo,
        buffers: *const c_void, texel_buffers: *const c_void,
    }
    FramebufferCreateInfo = 37 {
        flags: Flags, render_pass: RenderPass, count: u32, attachments: *const ImageView, width: u32, height: u32, layers: u32,
    }
    RenderPassCreateInfo = 38 {
        flags: Flags, attachment_count: u32, attachments: *const AttachmentDescription, subpass_count: u32,
        subpasses: *const SubpassDescription, dependency_count: u32, dependencies: *const SubpassDependency,
    }
    CommandPoolCreateInfo = 39 { flags: Flags, family: u32 }
    CommandBufferAllocateInfo = 40 { pool: CommandPool, level: i32, count: u32 }
    CommandBufferBeginInfo = 42 { flags: Flags, inheritance: *const c_void }
    RenderPassBeginInfo = 43 {
        render_pass: RenderPass, framebuffer: Framebuffer, area: Rect2D, clear_count: u32, clears: *const c_void,
    }
    ImageMemoryBarrier = 45 {
        src_access: Flags, dst_access: Flags, old_layout: i32, new_layout: i32, src_family: u32, dst_family: u32, image: Image,
        range: ImageSubresourceRange,
    }
    MemoryBarrier = 46 { src_access: Flags, dst_access: Flags }
    SwapchainCreateInfoKHR = 1000001000 {
        flags: Flags, surface: SurfaceKHR, min_image_count: u32, format: Format, color_space: i32, extent: Extent2D,
        array_layers: u32, usage: Flags, sharing_mode: i32, family_count: u32, families: *const u32, transform: Flags,
        composite_alpha: Flags, present_mode: i32, clipped: Bool32, old_swapchain: SwapchainKHR,
    }
    PresentInfoKHR = 1000001001 {
        wait_count: u32, waits: *const Semaphore, swapchain_count: u32, swapchains: *const SwapchainKHR,
        image_indices: *const u32, results: *mut Result,
    }
    DeviceQueueInfo2 = 1000145003 { flags: Flags, family: u32, index: u32 }
}

/// What starts every `infos` structure. `VkInstanceCreateInfo` and `VkDeviceCreateInfo` are only read this far.
#[repr(C)]
pub struct Base {
    pub s_type: i32,
    pub next: *const c_void,
}

/// The loader's note to a layer, in the chain of `VkInstanceCreateInfo` or `VkDeviceCreateInfo`.
#[repr(C)]
pub struct LayerCreateInfo {
    pub s_type: i32,
    pub next: *const c_void,
    pub function: i32,
    pub u: LayerCreateInfoData,
}
#[derive(Clone, Copy)]
#[repr(C)]
pub union LayerCreateInfoData {
    pub link: *const LayerLink,
    pub set_device_loader_data: Option<SetDeviceLoaderData>,
}
/// The next layer. In an instance's chain `get_device_proc_addr` is another function, which this layer never touches.
#[repr(C)]
pub struct LayerLink {
    pub next: *const LayerLink,
    pub get_instance_proc_addr: GetInstanceProcAddr,
    pub get_device_proc_addr: Option<GetDeviceProcAddr>,
}
#[repr(C)]
pub struct NegotiateLayerInterface {
    pub s_type: i32,
    pub next: *mut c_void,
    pub version: u32,
    pub get_instance_proc_addr: Option<GetInstanceProcAddr>,
    pub get_device_proc_addr: Option<GetDeviceProcAddr>,
    pub get_physical_device_proc_addr: VoidFunction,
}

pub type SetDeviceLoaderData = unsafe extern "system" fn(Device, CommandBuffer) -> Result;
pub type GetInstanceProcAddr = unsafe extern "system" fn(Instance, *const c_char) -> VoidFunction;
pub type GetDeviceProcAddr = unsafe extern "system" fn(Device, *const c_char) -> VoidFunction;
pub type CreateInstance = unsafe extern "system" fn(*const Base, Alloc, *mut Instance) -> Result;
pub type DestroyInstance = unsafe extern "system" fn(Instance, Alloc);
pub type CreateDevice = unsafe extern "system" fn(PhysicalDevice, *const Base, Alloc, *mut Device) -> Result;
pub type DestroyDevice = unsafe extern "system" fn(Device, Alloc);
pub type GetDeviceQueue = unsafe extern "system" fn(Device, u32, u32, *mut Queue);
pub type GetDeviceQueue2 = unsafe extern "system" fn(Device, *const DeviceQueueInfo2, *mut Queue);
pub type CreateSwapchain = unsafe extern "system" fn(Device, *const SwapchainCreateInfoKHR, Alloc, *mut SwapchainKHR) -> Result;
pub type DestroySwapchain = unsafe extern "system" fn(Device, SwapchainKHR, Alloc);
pub type QueuePresent = unsafe extern "system" fn(Queue, *const PresentInfoKHR) -> Result;

/// Functions by the name Vulkan gives them, all of them there or none.
macro_rules! functions {
    ($(#[$doc:meta])* $table:ident { $($field:ident = $name:literal ($($arg:ty),* $(,)?) $(-> $ret:ty)?;)* }) => {
        $(#[$doc])*
        #[derive(Clone, Copy)]
        pub struct $table { $(pub $field: unsafe extern "system" fn($($arg),*) $(-> $ret)?),* }
        impl $table {
            /// # Safety
            /// `find` gives Vulkan's own function of the name it is asked for.
            pub unsafe fn load(find: impl Fn(*const c_char) -> VoidFunction) -> Option<Self> {
                // SAFETY: the types are the ones Vulkan declares for these names.
                Some(unsafe {
                    Self {
                        $($field: std::mem::transmute::<
                            unsafe extern "system" fn(),
                            unsafe extern "system" fn($($arg),*) $(-> $ret)?,
                        >(find($name.as_ptr())?)),*
                    }
                })
            }
        }
    };
}

functions! {
    InstanceFunctions {
        queue_family_properties = c"vkGetPhysicalDeviceQueueFamilyProperties"(PhysicalDevice, *mut u32, *mut QueueFamilyProperties);
        memory_properties = c"vkGetPhysicalDeviceMemoryProperties"(PhysicalDevice, *mut PhysicalDeviceMemoryProperties);
        properties = c"vkGetPhysicalDeviceProperties"(PhysicalDevice, *mut PhysicalDeviceProperties);
        format_properties = c"vkGetPhysicalDeviceFormatProperties"(PhysicalDevice, Format, *mut FormatProperties);
        surface_capabilities = c"vkGetPhysicalDeviceSurfaceCapabilitiesKHR"
            (PhysicalDevice, SurfaceKHR, *mut SurfaceCapabilitiesKHR) -> Result;
    }
}

functions! {
    /// What the filter itself calls.
    DeviceFunctions {
        get_swapchain_images = c"vkGetSwapchainImagesKHR"(Device, SwapchainKHR, *mut u32, *mut Image) -> Result;
        queue_submit = c"vkQueueSubmit"(Queue, u32, *const SubmitInfo, Fence) -> Result;
        device_wait_idle = c"vkDeviceWaitIdle"(Device) -> Result;
        create_command_pool = c"vkCreateCommandPool"(Device, *const CommandPoolCreateInfo, Alloc, *mut CommandPool) -> Result;
        destroy_command_pool = c"vkDestroyCommandPool"(Device, CommandPool, Alloc);
        allocate_command_buffers = c"vkAllocateCommandBuffers"
            (Device, *const CommandBufferAllocateInfo, *mut CommandBuffer) -> Result;
        begin_command_buffer = c"vkBeginCommandBuffer"(CommandBuffer, *const CommandBufferBeginInfo) -> Result;
        end_command_buffer = c"vkEndCommandBuffer"(CommandBuffer) -> Result;
        reset_command_buffer = c"vkResetCommandBuffer"(CommandBuffer, Flags) -> Result;
        create_fence = c"vkCreateFence"(Device, *const FenceCreateInfo, Alloc, *mut Fence) -> Result;
        destroy_fence = c"vkDestroyFence"(Device, Fence, Alloc);
        wait_for_fences = c"vkWaitForFences"(Device, u32, *const Fence, Bool32, u64) -> Result;
        reset_fences = c"vkResetFences"(Device, u32, *const Fence) -> Result;
        get_fence_status = c"vkGetFenceStatus"(Device, Fence) -> Result;
        create_semaphore = c"vkCreateSemaphore"(Device, *const SemaphoreCreateInfo, Alloc, *mut Semaphore) -> Result;
        destroy_semaphore = c"vkDestroySemaphore"(Device, Semaphore, Alloc);
        create_image = c"vkCreateImage"(Device, *const ImageCreateInfo, Alloc, *mut Image) -> Result;
        destroy_image = c"vkDestroyImage"(Device, Image, Alloc);
        get_image_memory_requirements = c"vkGetImageMemoryRequirements"(Device, Image, *mut MemoryRequirements);
        allocate_memory = c"vkAllocateMemory"(Device, *const MemoryAllocateInfo, Alloc, *mut DeviceMemory) -> Result;
        free_memory = c"vkFreeMemory"(Device, DeviceMemory, Alloc);
        bind_image_memory = c"vkBindImageMemory"(Device, Image, DeviceMemory, u64) -> Result;
        map_memory = c"vkMapMemory"(Device, DeviceMemory, u64, u64, Flags, *mut *mut c_void) -> Result;
        create_buffer = c"vkCreateBuffer"(Device, *const BufferCreateInfo, Alloc, *mut Buffer) -> Result;
        destroy_buffer = c"vkDestroyBuffer"(Device, Buffer, Alloc);
        get_buffer_memory_requirements = c"vkGetBufferMemoryRequirements"(Device, Buffer, *mut MemoryRequirements);
        bind_buffer_memory = c"vkBindBufferMemory"(Device, Buffer, DeviceMemory, u64) -> Result;
        create_image_view = c"vkCreateImageView"(Device, *const ImageViewCreateInfo, Alloc, *mut ImageView) -> Result;
        destroy_image_view = c"vkDestroyImageView"(Device, ImageView, Alloc);
        create_sampler = c"vkCreateSampler"(Device, *const SamplerCreateInfo, Alloc, *mut Sampler) -> Result;
        destroy_sampler = c"vkDestroySampler"(Device, Sampler, Alloc);
        create_descriptor_set_layout = c"vkCreateDescriptorSetLayout"
            (Device, *const DescriptorSetLayoutCreateInfo, Alloc, *mut DescriptorSetLayout) -> Result;
        destroy_descriptor_set_layout = c"vkDestroyDescriptorSetLayout"(Device, DescriptorSetLayout, Alloc);
        create_descriptor_pool = c"vkCreateDescriptorPool"
            (Device, *const DescriptorPoolCreateInfo, Alloc, *mut DescriptorPool) -> Result;
        destroy_descriptor_pool = c"vkDestroyDescriptorPool"(Device, DescriptorPool, Alloc);
        allocate_descriptor_sets = c"vkAllocateDescriptorSets"
            (Device, *const DescriptorSetAllocateInfo, *mut DescriptorSet) -> Result;
        update_descriptor_sets = c"vkUpdateDescriptorSets"(Device, u32, *const WriteDescriptorSet, u32, *const c_void);
        create_pipeline_layout = c"vkCreatePipelineLayout"
            (Device, *const PipelineLayoutCreateInfo, Alloc, *mut PipelineLayout) -> Result;
        destroy_pipeline_layout = c"vkDestroyPipelineLayout"(Device, PipelineLayout, Alloc);
        create_shader_module = c"vkCreateShaderModule"(Device, *const ShaderModuleCreateInfo, Alloc, *mut ShaderModule) -> Result;
        destroy_shader_module = c"vkDestroyShaderModule"(Device, ShaderModule, Alloc);
        create_graphics_pipelines = c"vkCreateGraphicsPipelines"
            (Device, u64, u32, *const GraphicsPipelineCreateInfo, Alloc, *mut Pipeline) -> Result;
        destroy_pipeline = c"vkDestroyPipeline"(Device, Pipeline, Alloc);
        create_render_pass = c"vkCreateRenderPass"(Device, *const RenderPassCreateInfo, Alloc, *mut RenderPass) -> Result;
        destroy_render_pass = c"vkDestroyRenderPass"(Device, RenderPass, Alloc);
        create_framebuffer = c"vkCreateFramebuffer"(Device, *const FramebufferCreateInfo, Alloc, *mut Framebuffer) -> Result;
        destroy_framebuffer = c"vkDestroyFramebuffer"(Device, Framebuffer, Alloc);
        create_query_pool = c"vkCreateQueryPool"(Device, *const QueryPoolCreateInfo, Alloc, *mut QueryPool) -> Result;
        destroy_query_pool = c"vkDestroyQueryPool"(Device, QueryPool, Alloc);
        get_query_pool_results = c"vkGetQueryPoolResults"
            (Device, QueryPool, u32, u32, usize, *mut c_void, u64, Flags) -> Result;
        cmd_pipeline_barrier = c"vkCmdPipelineBarrier"
            (CommandBuffer, Flags, Flags, Flags, u32, *const MemoryBarrier, u32, *const c_void, u32, *const ImageMemoryBarrier);
        cmd_copy_image = c"vkCmdCopyImage"(CommandBuffer, Image, i32, Image, i32, u32, *const ImageCopy);
        cmd_copy_image_to_buffer = c"vkCmdCopyImageToBuffer"(CommandBuffer, Image, i32, Buffer, u32, *const BufferImageCopy);
        cmd_begin_render_pass = c"vkCmdBeginRenderPass"(CommandBuffer, *const RenderPassBeginInfo, i32);
        cmd_end_render_pass = c"vkCmdEndRenderPass"(CommandBuffer);
        cmd_bind_pipeline = c"vkCmdBindPipeline"(CommandBuffer, i32, Pipeline);
        cmd_bind_descriptor_sets = c"vkCmdBindDescriptorSets"
            (CommandBuffer, i32, PipelineLayout, u32, u32, *const DescriptorSet, u32, *const u32);
        cmd_push_constants = c"vkCmdPushConstants"(CommandBuffer, PipelineLayout, Flags, u32, u32, *const c_void);
        cmd_set_viewport = c"vkCmdSetViewport"(CommandBuffer, u32, u32, *const Viewport);
        cmd_set_scissor = c"vkCmdSetScissor"(CommandBuffer, u32, u32, *const Rect2D);
        cmd_draw = c"vkCmdDraw"(CommandBuffer, u32, u32, u32, u32);
        cmd_reset_query_pool = c"vkCmdResetQueryPool"(CommandBuffer, QueryPool, u32, u32);
        cmd_write_timestamp = c"vkCmdWriteTimestamp"(CommandBuffer, Flags, QueryPool, u32);
    }
}
