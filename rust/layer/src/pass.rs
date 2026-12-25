//! The filter on a Vulkan swap chain: a copy of the finished frame, the signal pass (the frame on the original grid, into
//! the signal texture) and the CRT pass (the signal texture into the same swap chain image).

use std::ffi::c_void;
use std::ptr::{null, null_mut};
use std::sync::{Arc, Mutex};

use phosphor_core::params::{Frame, PROBE_LINES, SIGNAL_H, SIGNAL_W, level8, level10, probe_pos};
use phosphor_core::shaders::{CRT_SPV, SIGNAL_SPV, VERT_SPV};
use phosphor_win::game::{Retry, game};
use phosphor_win::log;

use crate::{lock, vk};

/// Half floats hold linear light without banding. Every Vulkan driver can draw into them and read them.
const SIGNAL_FORMAT: vk::Format = vk::FORMAT_R16G16B16A16_SFLOAT;
const COLOR: vk::ImageSubresourceRange =
    vk::ImageSubresourceRange { aspect: vk::IMAGE_ASPECT_COLOR_BIT, base_mip: 0, mips: 1, base_layer: 0, layers: 1 };
const COLOR_LAYER: vk::ImageSubresourceLayers =
    vk::ImageSubresourceLayers { aspect: vk::IMAGE_ASPECT_COLOR_BIT, mip: 0, base_layer: 0, layers: 1 };

type Step<T = ()> = Result<T, vk::Result>;
fn check(r: vk::Result) -> Step {
    if r == vk::SUCCESS { Ok(()) } else { Err(r) }
}

/// What the filter needs of a device, and the functions it draws with.
pub struct Pass {
    instance: vk::InstanceFunctions,
    vk: vk::DeviceFunctions,
    physical: vk::PhysicalDevice,
    device: vk::Device,
    /// Command buffers are dispatchable: ones a layer makes need the loader's data.
    set_loader_data: Option<vk::SetDeviceLoaderData>,
    families: Vec<vk::QueueFamilyProperties>,
    memory: vk::PhysicalDeviceMemoryProperties,
    /// Nanoseconds per timestamp step.
    timestamp_period: f32,
    shared: Mutex<Option<Shared>>,
    retired: Mutex<Vec<Retired>>,
}

/// The same for every swap chain, made with the first one.
#[derive(Clone, Copy, Default)]
struct Shared {
    sampler: vk::Sampler,
    set_layout: vk::DescriptorSetLayout,
    layout: vk::PipelineLayout,
    vert: vk::ShaderModule,
    signal: vk::ShaderModule,
    crt: vk::ShaderModule,
}

/// A swap chain of the game.
#[derive(Default)]
pub struct Swapchain {
    pictures: Pictures,
    /// Its format, color space, present mode and usage allow filtering.
    pub usable: bool,
    /// Setting up or a submit failed: frames pass through until `retry` is ready.
    pub failed: bool,
    pub retry: Retry,
    /// Made at the first present.
    objects: Option<Objects>,
}

#[derive(Clone, Copy, Default)]
struct Pictures {
    format: vk::Format,
    /// The sRGB twin of an 8-bit UNORM format when it can be read with filtering, so filtering works on light.
    copy_format: vk::Format,
    extent: vk::Extent2D,
    /// The images hold sRGB values the GPU doesn't know about: the shader encodes on write, or decodes on read.
    encode_srgb: bool,
    decode_srgb: bool,
    /// The copy can be read back, to look for black bars.
    probeable: bool,
}

/// The GPU objects of one swap chain, for the queue family that presents it.
#[derive(Default)]
struct Objects {
    family: u32,
    pool: vk::CommandPool,
    descriptors: vk::DescriptorPool,
    queries: vk::QueryPool,
    signal_pass: vk::RenderPass,
    signal_pipeline: vk::Pipeline,
    crt_pass: vk::RenderPass,
    crt_pipeline: vk::Pipeline,
    layout: vk::PipelineLayout,
    slots: Vec<Slot>,
    /// One per semaphore the game's present waits for.
    wait_stages: Vec<vk::Flags>,
    /// The brightness of a probe's pixels.
    levels: Vec<u8>,
}

/// Every image of the swap chain has its own copy and signal texture, so frames in flight never share one and no queue
/// has to be waited for.
#[derive(Default)]
struct Slot {
    image: vk::Image,
    view: vk::ImageView,
    framebuffer: vk::Framebuffer,
    commands: vk::CommandBuffer,
    fence: vk::Fence,
    done: vk::Semaphore,
    copy: Texture,
    signal: Texture,
    signal_framebuffer: vk::Framebuffer,
    probe: Option<Probe>,
    /// The last submit wrote timestamps, and copied a probe.
    timed: bool,
    probing: bool,
}

/// A picture a shader reads.
#[derive(Clone, Copy, Default)]
struct Texture {
    image: vk::Image,
    memory: vk::DeviceMemory,
    view: vk::ImageView,
    set: vk::DescriptorSet,
}

/// One-pixel columns, then rows, of the copy in memory the CPU reads once the slot's fence has signaled.
struct Probe {
    buffer: vk::Buffer,
    memory: vk::DeviceMemory,
    /// Mapped as long as the buffer lives.
    data: *const u32,
}
// SAFETY: the mapping belongs to the device, not to a thread.
unsafe impl Send for Probe {}

/// Objects of a swap chain that is gone or made anew. A present may still wait for their semaphores, so they go after a
/// few more presents, once their fences have signaled.
struct Retired {
    objects: Objects,
    presents_left: u32,
}

/// A frame the filter is drawing.
pub struct Drawn {
    /// What the present must wait for.
    pub done: vk::Semaphore,
    /// The cost of an earlier frame.
    pub gpu_ms: Option<f64>,
    pub probes: bool,
}

fn is_srgb(f: vk::Format) -> bool {
    matches!(f, vk::FORMAT_B8G8R8A8_SRGB | vk::FORMAT_R8G8B8A8_SRGB | vk::FORMAT_A8B8G8R8_SRGB_PACK32)
}
fn is_packed10(f: vk::Format) -> bool {
    matches!(f, vk::FORMAT_A2B10G10R10_UNORM_PACK32 | vk::FORMAT_A2R10G10B10_UNORM_PACK32)
}
fn srgb_twin(f: vk::Format) -> Option<vk::Format> {
    match f {
        vk::FORMAT_B8G8R8A8_UNORM => Some(vk::FORMAT_B8G8R8A8_SRGB),
        vk::FORMAT_R8G8B8A8_UNORM => Some(vk::FORMAT_R8G8B8A8_SRGB),
        vk::FORMAT_A8B8G8R8_UNORM_PACK32 => Some(vk::FORMAT_A8B8G8R8_SRGB_PACK32),
        _ => None,
    }
}

impl Pass {
    /// # Safety
    /// The functions belong to `physical` and to `device`, which was made from it.
    pub unsafe fn new(
        instance: vk::InstanceFunctions,
        vk: vk::DeviceFunctions,
        physical: vk::PhysicalDevice,
        device: vk::Device,
        set_loader_data: Option<vk::SetDeviceLoaderData>,
    ) -> Pass {
        let mut memory = vk::PhysicalDeviceMemoryProperties::default();
        let mut properties = vk::PhysicalDeviceProperties::default();
        let mut count = 0;
        // SAFETY: the driver fills in what there is room for.
        let families = unsafe {
            (instance.memory_properties)(physical, &mut memory);
            (instance.properties)(physical, &mut properties);
            (instance.queue_family_properties)(physical, &mut count, null_mut());
            let mut families = vec![vk::QueueFamilyProperties::default(); count as usize];
            (instance.queue_family_properties)(physical, &mut count, families.as_mut_ptr());
            families
        };
        let timestamp_period = properties.timestamp_period;
        let (shared, retired) = Default::default();
        Pass { instance, vk, physical, device, set_loader_data, families, memory, timestamp_period, shared, retired }
    }

    pub fn has_graphics(&self, family: u32) -> bool {
        self.families.get(family as usize).is_some_and(|f| f.queue_flags & vk::QUEUE_GRAPHICS_BIT != 0)
    }

    fn format_can(&self, f: vk::Format, need: vk::Flags) -> bool {
        let mut can = vk::FormatProperties::default();
        // SAFETY: the driver fills in `can`.
        unsafe { (self.instance.format_properties)(self.physical, f, &mut can) };
        can.optimal & need == need
    }

    /// How to filter the swap chain the game asks for: normal color, 8 or 10 bits, one layer, normal present modes.
    pub fn plan(&self, ci: &vk::SwapchainCreateInfoKHR) -> Swapchain {
        let shared = [vk::PRESENT_MODE_SHARED_DEMAND_REFRESH_KHR, vk::PRESENT_MODE_SHARED_CONTINUOUS_REFRESH_KHR];
        let known = is_srgb(ci.format) || srgb_twin(ci.format).is_some() || is_packed10(ci.format);
        let normal = known
            && ci.color_space == vk::COLOR_SPACE_SRGB_NONLINEAR_KHR
            && ci.array_layers == 1
            && !shared.contains(&ci.present_mode);
        let usage = vk::IMAGE_USAGE_TRANSFER_SRC_BIT | vk::IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
        let sample = vk::FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT | vk::FORMAT_FEATURE_TRANSFER_DST_BIT;
        let copy_format = srgb_twin(ci.format).filter(|twin| self.format_can(*twin, sample)).unwrap_or(ci.format);
        let usable = normal
            && {
                let mut caps = vk::SurfaceCapabilitiesKHR::default();
                // SAFETY: the driver fills in `caps`.
                let r = unsafe { (self.instance.surface_capabilities)(self.physical, ci.surface, &mut caps) };
                r == vk::SUCCESS && caps.supported_usage & usage == usage
            }
            && self.format_can(ci.format, vk::FORMAT_FEATURE_COLOR_ATTACHMENT_BIT)
            && self.format_can(copy_format, sample);
        if !usable {
            log!(
                "Swapchain not filtered (format {}, color space {}, present mode {}): this version handles SDR only.",
                ci.format,
                ci.color_space,
                ci.present_mode
            );
        }
        let pictures = Pictures {
            format: ci.format,
            copy_format,
            extent: ci.extent,
            encode_srgb: !is_srgb(ci.format),
            decode_srgb: !is_srgb(copy_format),
            probeable: self.format_can(copy_format, vk::FORMAT_FEATURE_TRANSFER_SRC_BIT),
        };
        Swapchain { pictures, usable, ..Swapchain::default() }
    }

    fn memory_type(&self, bits: u32, flags: vk::Flags) -> Option<u32> {
        let types = self.memory.types.iter().take(self.memory.type_count as usize);
        (0u32..).zip(types).find(|(i, t)| bits >> i & 1 != 0 && t.property_flags & flags == flags).map(|(i, _)| i)
    }

    fn allocate(&self, need: &vk::MemoryRequirements, kinds: &[vk::Flags]) -> Step<vk::DeviceMemory> {
        let kind = kinds.iter().find_map(|k| self.memory_type(need.memory_type_bits, *k));
        let info = vk::MemoryAllocateInfo {
            size: need.size,
            memory_type: kind.ok_or(vk::ERROR_INITIALIZATION_FAILED)?,
            ..Default::default()
        };
        let mut memory = vk::DeviceMemory::default();
        // SAFETY: `info` outlives the call.
        check(unsafe { (self.vk.allocate_memory)(self.device, &info, null(), &mut memory) })?;
        Ok(memory)
    }

    fn shared(&self) -> Step<Shared> {
        let mut slot = lock(&self.shared);
        if let Some(shared) = *slot {
            return Ok(shared);
        }
        let mut shared = Shared::default();
        if let Err(e) = self.make_shared(&mut shared) {
            self.free_shared(&shared);
            return Err(e);
        }
        *slot = Some(shared);
        Ok(shared)
    }

    fn make_shared(&self, s: &mut Shared) -> Step {
        let (d, vk) = (self.device, &self.vk);
        let sampler = vk::SamplerCreateInfo {
            mag_filter: vk::FILTER_LINEAR,
            min_filter: vk::FILTER_LINEAR,
            address_u: vk::SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
            address_v: vk::SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
            address_w: vk::SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
            ..Default::default()
        };
        // Both passes push 128 bytes, the most every driver allows.
        let range = vk::PushConstantRange { stages: vk::SHADER_STAGE_FRAGMENT_BIT, offset: 0, size: 128 };
        // SAFETY: every structure and what it points to outlives its call.
        unsafe {
            check((vk.create_sampler)(d, &sampler, null(), &mut s.sampler))?;
            let binding = vk::DescriptorSetLayoutBinding {
                binding: 0,
                descriptor_type: vk::DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                count: 1,
                stages: vk::SHADER_STAGE_FRAGMENT_BIT,
                immutable_samplers: &s.sampler,
            };
            let set = vk::DescriptorSetLayoutCreateInfo { count: 1, bindings: &binding, ..Default::default() };
            check((vk.create_descriptor_set_layout)(d, &set, null(), &mut s.set_layout))?;
            let layout = vk::PipelineLayoutCreateInfo {
                set_count: 1,
                sets: &s.set_layout,
                range_count: 1,
                ranges: &range,
                ..Default::default()
            };
            check((vk.create_pipeline_layout)(d, &layout, null(), &mut s.layout))?;
            for (code, module) in [(VERT_SPV, &mut s.vert), (SIGNAL_SPV, &mut s.signal), (CRT_SPV, &mut s.crt)] {
                let code: Vec<u32> = code.as_chunks().0.iter().map(|w| u32::from_le_bytes(*w)).collect();
                let info = vk::ShaderModuleCreateInfo { code_size: code.len() * 4, code: code.as_ptr(), ..Default::default() };
                check((vk.create_shader_module)(d, &info, null(), module))?;
            }
        }
        Ok(())
    }

    fn free_shared(&self, s: &Shared) {
        let (d, vk) = (self.device, &self.vk);
        // SAFETY: nothing uses them any more; Vulkan ignores the ones that were never made.
        unsafe {
            for module in [s.vert, s.signal, s.crt] {
                (vk.destroy_shader_module)(d, module, null());
            }
            (vk.destroy_pipeline_layout)(d, s.layout, null());
            (vk.destroy_descriptor_set_layout)(d, s.set_layout, null());
            (vk.destroy_sampler)(d, s.sampler, null());
        }
    }

    /// A render pass that overwrites a whole image.
    fn render_pass(&self, format: vk::Format, layouts: [i32; 2], order: [vk::SubpassDependency; 2]) -> Step<vk::RenderPass> {
        let color = vk::AttachmentDescription {
            format,
            samples: vk::SAMPLE_COUNT_1_BIT,
            load_op: vk::ATTACHMENT_LOAD_OP_DONT_CARE,
            store_op: vk::ATTACHMENT_STORE_OP_STORE,
            stencil_load_op: vk::ATTACHMENT_LOAD_OP_DONT_CARE,
            stencil_store_op: vk::ATTACHMENT_STORE_OP_DONT_CARE,
            initial_layout: layouts[0],
            final_layout: layouts[1],
            ..Default::default()
        };
        let target = vk::AttachmentReference { attachment: 0, layout: vk::IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
        let subpass = vk::SubpassDescription {
            bind_point: vk::PIPELINE_BIND_POINT_GRAPHICS,
            color_count: 1,
            colors: &target,
            ..Default::default()
        };
        let info = vk::RenderPassCreateInfo {
            attachment_count: 1,
            attachments: &color,
            subpass_count: 1,
            subpasses: &subpass,
            dependency_count: 2,
            dependencies: order.as_ptr(),
            ..Default::default()
        };
        let mut pass = vk::RenderPass::default();
        // SAFETY: `info` and what it points to outlive the call.
        check(unsafe { (self.vk.create_render_pass)(self.device, &info, null(), &mut pass) })?;
        Ok(pass)
    }

    fn pipeline(&self, shared: &Shared, fragment: vk::ShaderModule, render_pass: vk::RenderPass) -> Step<vk::Pipeline> {
        let stage =
            |stage, module| vk::PipelineShaderStageCreateInfo { stage, module, name: c"main".as_ptr(), ..Default::default() };
        let stages = [stage(vk::SHADER_STAGE_VERTEX_BIT, shared.vert), stage(vk::SHADER_STAGE_FRAGMENT_BIT, fragment)];
        let assembly =
            vk::PipelineInputAssemblyStateCreateInfo { topology: vk::PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, ..Default::default() };
        let viewport = vk::PipelineViewportStateCreateInfo { viewport_count: 1, scissor_count: 1, ..Default::default() };
        let vertices = vk::PipelineVertexInputStateCreateInfo::default(); // the shader makes them up
        let raster = vk::PipelineRasterizationStateCreateInfo { line_width: 1.0, ..Default::default() };
        let samples = vk::PipelineMultisampleStateCreateInfo { samples: vk::SAMPLE_COUNT_1_BIT, ..Default::default() };
        let write_all = vk::PipelineColorBlendAttachmentState { write_mask: 0xF, ..Default::default() };
        let blend = vk::PipelineColorBlendStateCreateInfo { attachment_count: 1, attachments: &write_all, ..Default::default() };
        let states = [vk::DYNAMIC_STATE_VIEWPORT, vk::DYNAMIC_STATE_SCISSOR];
        let dynamic = vk::PipelineDynamicStateCreateInfo { count: 2, states: states.as_ptr(), ..Default::default() };
        let info = vk::GraphicsPipelineCreateInfo {
            stage_count: 2,
            stages: stages.as_ptr(),
            vertex_input: &vertices,
            input_assembly: &assembly,
            viewport: &viewport,
            rasterization: &raster,
            multisample: &samples,
            color_blend: &blend,
            dynamic: &dynamic,
            layout: shared.layout,
            render_pass,
            ..Default::default()
        };
        let mut pipeline = vk::Pipeline::default();
        // SAFETY: `info` and what it points to outlive the call.
        check(unsafe { (self.vk.create_graphics_pipelines)(self.device, 0, 1, &info, null(), &mut pipeline) })?;
        Ok(pipeline)
    }

    fn view(&self, image: vk::Image, format: vk::Format) -> Step<vk::ImageView> {
        let info =
            vk::ImageViewCreateInfo { image, view_type: vk::IMAGE_VIEW_TYPE_2D, format, range: COLOR, ..Default::default() };
        let mut view = vk::ImageView::default();
        // SAFETY: `info` outlives the call.
        check(unsafe { (self.vk.create_image_view)(self.device, &info, null(), &mut view) })?;
        Ok(view)
    }

    fn framebuffer(&self, render_pass: vk::RenderPass, view: vk::ImageView, size: vk::Extent2D) -> Step<vk::Framebuffer> {
        let info = vk::FramebufferCreateInfo {
            render_pass,
            count: 1,
            attachments: &view,
            width: size.width,
            height: size.height,
            layers: 1,
            ..Default::default()
        };
        let mut framebuffer = vk::Framebuffer::default();
        // SAFETY: `info` outlives the call.
        check(unsafe { (self.vk.create_framebuffer)(self.device, &info, null(), &mut framebuffer) })?;
        Ok(framebuffer)
    }

    /// Fills `t` as it goes, so a failure leaves nothing behind that `free_objects` doesn't know.
    fn texture(
        &self,
        t: &mut Texture,
        format: vk::Format,
        size: vk::Extent2D,
        usage: vk::Flags,
        pool: vk::DescriptorPool,
        shared: &Shared,
    ) -> Step {
        let (d, vk) = (self.device, &self.vk);
        let info = vk::ImageCreateInfo {
            image_type: vk::IMAGE_TYPE_2D,
            format,
            extent: vk::Extent3D { width: size.width, height: size.height, depth: 1 },
            mips: 1,
            layers: 1,
            samples: vk::SAMPLE_COUNT_1_BIT,
            usage: usage | vk::IMAGE_USAGE_SAMPLED_BIT,
            ..Default::default()
        };
        let mut need = vk::MemoryRequirements::default();
        // SAFETY: every structure and what it points to outlives its call.
        unsafe {
            check((vk.create_image)(d, &info, null(), &mut t.image))?;
            (vk.get_image_memory_requirements)(d, t.image, &mut need);
            t.memory = self.allocate(&need, &[vk::MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0])?;
            check((vk.bind_image_memory)(d, t.image, t.memory, 0))?;
            t.view = self.view(t.image, format)?;
            let sets = vk::DescriptorSetAllocateInfo { pool, count: 1, layouts: &shared.set_layout, ..Default::default() };
            check((vk.allocate_descriptor_sets)(d, &sets, &mut t.set))?;
            let picture = vk::DescriptorImageInfo {
                sampler: vk::Sampler::default(), // the layout has it
                view: t.view,
                layout: vk::IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            };
            let write = vk::WriteDescriptorSet {
                set: t.set,
                count: 1,
                descriptor_type: vk::DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                images: &picture,
                ..Default::default()
            };
            (vk.update_descriptor_sets)(d, 1, &write, 0, null());
        }
        Ok(())
    }

    fn build(&self, s: &Pictures, handle: vk::SwapchainKHR, family: u32) -> Option<Objects> {
        let mut o = Objects { family, ..Objects::default() };
        if self.fill(&mut o, s, handle).is_err() {
            self.free_objects(o); // never submitted
            return None;
        }
        log!(
            "Swapchain {}x{} ready (format {}, {} images, {}).",
            s.extent.width,
            s.extent.height,
            s.format,
            o.slots.len(),
            if s.encode_srgb { "UNORM, encoded by the shader" } else { "sRGB format" }
        );
        Some(o)
    }

    fn fill(&self, o: &mut Objects, s: &Pictures, handle: vk::SwapchainKHR) -> Step {
        let (d, vk) = (self.device, &self.vk);
        let set_loader_data = self.set_loader_data.ok_or(vk::ERROR_INITIALIZATION_FAILED)?;
        let shared = self.shared()?;
        o.layout = shared.layout;

        let mut count = 0;
        // SAFETY: the driver writes `count` images at most.
        let images = unsafe {
            check((vk.get_swapchain_images)(d, handle, &mut count, null_mut()))?;
            let mut images = vec![vk::Image::default(); count as usize];
            check((vk.get_swapchain_images)(d, handle, &mut count, images.as_mut_ptr()))?;
            images
        };
        if images.is_empty() {
            return Err(vk::ERROR_INITIALIZATION_FAILED);
        }

        let order = |src_subpass, src_stages, src_access, dst_subpass, dst_stages, dst_access| vk::SubpassDependency {
            src_subpass,
            dst_subpass,
            src_stages,
            dst_stages,
            src_access,
            dst_access,
            flags: 0,
        };
        const OUTSIDE: u32 = vk::SUBPASS_EXTERNAL;
        const DRAW: vk::Flags = vk::PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        const WRITE: vk::Flags = vk::ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        const SHADE: vk::Flags = vk::PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
        // The last frame's CRT pass read this texture (the fence was waited for; this orders it anyway), and this frame's
        // CRT pass reads what is written now.
        o.signal_pass = self.render_pass(
            SIGNAL_FORMAT,
            [vk::IMAGE_LAYOUT_UNDEFINED, vk::IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL],
            [order(OUTSIDE, SHADE, 0, 0, DRAW, WRITE), order(0, DRAW, WRITE, OUTSIDE, SHADE, vk::ACCESS_SHADER_READ_BIT)],
        )?;
        // The copy out of the swap chain's image must finish before the pass writes it.
        o.crt_pass = self.render_pass(
            s.format,
            [vk::IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, vk::IMAGE_LAYOUT_PRESENT_SRC_KHR],
            [
                order(OUTSIDE, vk::PIPELINE_STAGE_TRANSFER_BIT, 0, 0, DRAW, WRITE),
                order(0, DRAW, WRITE, OUTSIDE, vk::PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0),
            ],
        )?;
        o.signal_pipeline = self.pipeline(&shared, shared.signal, o.signal_pass)?;
        o.crt_pipeline = self.pipeline(&shared, shared.crt, o.crt_pass)?;

        let pool = vk::CommandPoolCreateInfo {
            flags: vk::COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,
            family: o.family,
            ..Default::default()
        };
        let size = vk::DescriptorPoolSize { descriptor_type: vk::DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, count: 2 * count };
        let sets = vk::DescriptorPoolCreateInfo { max_sets: 2 * count, size_count: 1, sizes: &size, ..Default::default() };
        let mut commands = vec![vk::CommandBuffer::default(); images.len()];
        // SAFETY: every structure and what it points to outlives its call; `commands` has room for `count`.
        unsafe {
            check((vk.create_command_pool)(d, &pool, null(), &mut o.pool))?;
            check((vk.create_descriptor_pool)(d, &sets, null(), &mut o.descriptors))?;
            if self.families.get(o.family as usize).is_some_and(|f| f.timestamp_valid_bits > 0) {
                let queries =
                    vk::QueryPoolCreateInfo { query_type: vk::QUERY_TYPE_TIMESTAMP, count: 2 * count, ..Default::default() };
                if (vk.create_query_pool)(d, &queries, null(), &mut o.queries) != vk::SUCCESS {
                    o.queries = vk::QueryPool::default(); // then the cost stays unknown
                }
            }
            let buffers = vk::CommandBufferAllocateInfo { pool: o.pool, count, ..Default::default() };
            check((vk.allocate_command_buffers)(d, &buffers, commands.as_mut_ptr()))?;
        }

        let keep = if s.probeable { vk::IMAGE_USAGE_TRANSFER_SRC_BIT } else { 0 };
        let signal_size = vk::Extent2D { width: SIGNAL_W, height: SIGNAL_H };
        o.slots.reserve_exact(images.len());
        for (image, commands) in images.into_iter().zip(commands) {
            o.slots.push(Slot { image, commands, ..Slot::default() });
            let Some(slot) = o.slots.last_mut() else { break };
            // SAFETY: the command buffer was made from this device.
            check(unsafe { set_loader_data(d, commands) })?;
            slot.view = self.view(image, s.format)?;
            slot.framebuffer = self.framebuffer(o.crt_pass, slot.view, s.extent)?;
            let usage = vk::IMAGE_USAGE_TRANSFER_DST_BIT | keep;
            self.texture(&mut slot.copy, s.copy_format, s.extent, usage, o.descriptors, &shared)?;
            let usage = vk::IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
            self.texture(&mut slot.signal, SIGNAL_FORMAT, signal_size, usage, o.descriptors, &shared)?;
            slot.signal_framebuffer = self.framebuffer(o.signal_pass, slot.signal.view, signal_size)?;
            let fence = vk::FenceCreateInfo { flags: vk::FENCE_CREATE_SIGNALED_BIT, ..Default::default() };
            // SAFETY: both structures outlive their calls.
            unsafe {
                check((vk.create_fence)(d, &fence, null(), &mut slot.fence))?;
                check((vk.create_semaphore)(d, &Default::default(), null(), &mut slot.done))?;
            }
        }
        Ok(())
    }

    /// Only when nothing can still use them.
    fn free_objects(&self, o: Objects) {
        let (d, vk) = (self.device, &self.vk);
        // SAFETY: as above; Vulkan ignores the ones that were never made.
        unsafe {
            for slot in &o.slots {
                (vk.destroy_fence)(d, slot.fence, null());
                (vk.destroy_semaphore)(d, slot.done, null());
                (vk.destroy_framebuffer)(d, slot.framebuffer, null());
                (vk.destroy_framebuffer)(d, slot.signal_framebuffer, null());
                (vk.destroy_image_view)(d, slot.view, null());
                for texture in [slot.copy, slot.signal] {
                    (vk.destroy_image_view)(d, texture.view, null());
                    (vk.destroy_image)(d, texture.image, null());
                    (vk.free_memory)(d, texture.memory, null());
                }
                if let Some(probe) = &slot.probe {
                    (vk.destroy_buffer)(d, probe.buffer, null());
                    (vk.free_memory)(d, probe.memory, null()); // unmaps it
                }
            }
            (vk.destroy_query_pool)(d, o.queries, null());
            (vk.destroy_descriptor_pool)(d, o.descriptors, null());
            for pipeline in [o.signal_pipeline, o.crt_pipeline] {
                (vk.destroy_pipeline)(d, pipeline, null());
            }
            for pass in [o.signal_pass, o.crt_pass] {
                (vk.destroy_render_pass)(d, pass, null());
            }
            (vk.destroy_command_pool)(d, o.pool, null()); // frees the command buffers too
        }
    }

    /// Puts a swap chain's objects aside, to be freed without waiting.
    pub fn retire(&self, s: &mut Swapchain) {
        if let Some(objects) = s.objects.take() {
            lock(&self.retired).push(Retired { objects, presents_left: 8 });
        }
    }

    /// Once per present.
    pub fn collect_retired(&self) {
        let signaled = |slot: &Slot| {
            // SAFETY: the fence is this device's.
            slot.fence.0 == 0 || unsafe { (self.vk.get_fence_status)(self.device, slot.fence) } == vk::SUCCESS
        };
        let ready: Vec<Retired> = lock(&self.retired)
            .extract_if(.., |r| {
                r.presents_left = r.presents_left.saturating_sub(1);
                r.presents_left == 0 && r.objects.slots.iter().all(signaled)
            })
            .collect();
        for r in ready {
            self.free_objects(r.objects);
        }
    }

    /// Everything, before the device goes.
    /// # Safety
    /// The game uses the device no more.
    pub unsafe fn free(&self, swapchains: impl Iterator<Item = Arc<Mutex<Swapchain>>>) {
        for s in swapchains {
            self.retire(&mut lock(&s));
        }
        // SAFETY: the device is still there.
        unsafe { (self.vk.device_wait_idle)(self.device) };
        for r in std::mem::take(&mut *lock(&self.retired)) {
            self.free_objects(r.objects);
        }
        if let Some(shared) = lock(&self.shared).take() {
            self.free_shared(&shared);
        }
    }

    /// Filters image `index`. `None`: it passes through.
    /// # Safety
    /// The image is one of `handle`'s that the game acquired, and `info` is its present on `queue`, of `family`.
    pub unsafe fn run(
        &self,
        s: &mut Swapchain,
        handle: vk::SwapchainKHR,
        queue: vk::Queue,
        family: u32,
        index: usize,
        info: &vk::PresentInfoKHR,
    ) -> Option<Drawn> {
        if s.objects.as_ref().is_some_and(|o| o.family != family) {
            self.retire(s); // presented from another kind of queue now
        }
        let pictures = s.pictures;
        if s.objects.is_none() {
            s.objects = self.build(&pictures, handle, family);
        }
        let Some(objects) = &mut s.objects else {
            s.failed = true;
            s.retry.failed("Vulkan: could not set up the filter for this swapchain");
            return None;
        };
        // SAFETY: as this function's.
        unsafe { self.draw(&pictures, objects, queue, index, info) }.unwrap_or_else(|_| {
            s.failed = true;
            s.retry.failed("Vulkan: submit failed");
            None
        })
    }

    /// An error means that the submit failed, and the objects are of no more use.
    /// # Safety
    /// As `run`.
    unsafe fn draw(
        &self,
        s: &Pictures,
        o: &mut Objects,
        queue: vk::Queue,
        index: usize,
        info: &vk::PresentInfoKHR,
    ) -> Step<Option<Drawn>> {
        let (d, vk) = (self.device, &self.vk);
        let Some(slot) = o.slots.get_mut(index) else { return Ok(None) };
        // Signaled already in the normal case: the game showed this image and got it back since the slot's last submit.
        // SAFETY: the fence is this device's.
        if unsafe { (vk.wait_for_fences)(d, 1, &slot.fence, 1, 2_000_000_000) } != vk::SUCCESS {
            return Ok(None);
        }
        if std::mem::take(&mut slot.probing) {
            read_probe(s, slot, &mut o.levels);
        }
        let probing = s.probeable && game().wants_probe() && self.make_probe(s.extent, slot);
        let gpu_ms = if slot.timed { self.time_taken(o.queries, index) } else { None };
        // SAFETY: the fence says that the slot's commands have finished, so they can be recorded anew.
        if unsafe { self.record(s, o, index, probing) }.is_err() {
            return Ok(None);
        }

        o.wait_stages.resize(info.wait_count as usize, vk::PIPELINE_STAGE_ALL_COMMANDS_BIT);
        let Some(slot) = o.slots.get_mut(index) else { return Ok(None) };
        let submit = vk::SubmitInfo {
            wait_count: info.wait_count,
            waits: info.waits,
            wait_stages: o.wait_stages.as_ptr(),
            command_count: 1,
            commands: &slot.commands,
            signal_count: 1,
            signals: &slot.done,
            ..Default::default()
        };
        // SAFETY: `submit` and what it points to outlive the call. The game may not use the queue on another thread meanwhile.
        unsafe {
            // Only now, so nothing above leaves the fence unsignaled.
            (vk.reset_fences)(d, 1, &slot.fence);
            check((vk.queue_submit)(queue, 1, &submit, slot.fence)).inspect_err(|_| {
                // Nothing will signal this fence. Without it the other slots' fences decide when the objects can go.
                (vk.destroy_fence)(d, slot.fence, null());
                slot.fence = vk::Fence::default();
            })?;
        }
        slot.timed = o.queries.0 != 0;
        slot.probing = probing;
        Ok(Some(Drawn { done: slot.done, gpu_ms, probes: probing }))
    }

    /// Milliseconds the slot's last frame took on the GPU.
    fn time_taken(&self, queries: vk::QueryPool, index: usize) -> Option<f64> {
        let mut times = [0u64; 2];
        let (first, size, out) = (2 * index as u32, size_of_val(&times), times.as_mut_ptr().cast());
        // SAFETY: room for two results of 8 bytes.
        let r =
            unsafe { (self.vk.get_query_pool_results)(self.device, queries, first, 2, size, out, 8, vk::QUERY_RESULT_64_BIT) };
        let steps = times[1].checked_sub(times[0]).filter(|_| r == vk::SUCCESS)?;
        Some(steps as f64 * f64::from(self.timestamp_period) / 1e6)
    }

    fn barrier(
        &self,
        commands: vk::CommandBuffer,
        image: vk::Image,
        layouts: [i32; 2],
        access: [vk::Flags; 2],
        stages: [u32; 2],
    ) {
        let b = vk::ImageMemoryBarrier {
            src_access: access[0],
            dst_access: access[1],
            old_layout: layouts[0],
            new_layout: layouts[1],
            src_family: vk::QUEUE_FAMILY_IGNORED,
            dst_family: vk::QUEUE_FAMILY_IGNORED,
            image,
            range: COLOR,
            ..Default::default()
        };
        // SAFETY: `b` outlives the call; the commands are being recorded.
        unsafe { (self.vk.cmd_pipeline_barrier)(commands, stages[0], stages[1], 0, 0, null(), 0, null(), 1, &b) };
    }

    /// # Safety
    /// Nothing uses the slot's commands any more.
    unsafe fn record(&self, s: &Pictures, o: &Objects, index: usize, probing: bool) -> Step {
        use vk::{
            ACCESS_SHADER_READ_BIT as SHADER_READ, ACCESS_TRANSFER_READ_BIT as READ, ACCESS_TRANSFER_WRITE_BIT as WRITE,
            IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL as SHADER, IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL as TO,
            IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL as FROM, PIPELINE_STAGE_FRAGMENT_SHADER_BIT as SHADE,
            PIPELINE_STAGE_TRANSFER_BIT as COPY,
        };
        let slot = o.slots.get(index).ok_or(vk::ERROR_INITIALIZATION_FAILED)?;
        let (vk, c, copy) = (&self.vk, slot.commands, slot.copy.image);
        let queries = (o.queries.0 != 0).then_some((o.queries, 2 * index as u32));
        let vk::Extent2D { width, height } = s.extent;
        // SAFETY: every structure and what it points to outlives its call, and the objects are the slot's own.
        unsafe {
            check((vk.reset_command_buffer)(c, 0))?;
            let begin = vk::CommandBufferBeginInfo { flags: vk::COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT, ..Default::default() };
            check((vk.begin_command_buffer)(c, &begin))?;
            if let Some((pool, first)) = queries {
                (vk.cmd_reset_query_pool)(c, pool, first, 2);
                (vk.cmd_write_timestamp)(c, vk::PIPELINE_STAGE_TOP_OF_PIPE_BIT, pool, first);
            }

            // What the game wrote is visible through its semaphores. The copy's old contents aren't needed.
            let all = [vk::PIPELINE_STAGE_ALL_COMMANDS_BIT, COPY];
            self.barrier(c, slot.image, [vk::IMAGE_LAYOUT_PRESENT_SRC_KHR, FROM], [0, READ], all);
            let top = [vk::PIPELINE_STAGE_TOP_OF_PIPE_BIT, COPY];
            self.barrier(c, copy, [vk::IMAGE_LAYOUT_UNDEFINED, TO], [0, WRITE], top);
            let whole = vk::ImageCopy {
                src: COLOR_LAYER,
                dst: COLOR_LAYER,
                extent: vk::Extent3D { width, height, depth: 1 },
                ..Default::default()
            };
            (vk.cmd_copy_image)(c, slot.image, FROM, copy, TO, 1, &whole);
            if let Some(probe) = slot.probe.as_ref().filter(|_| probing) {
                self.barrier(c, copy, [TO, FROM], [WRITE, READ], [COPY, COPY]);
                let regions = probe_regions(width, height);
                (vk.cmd_copy_image_to_buffer)(c, copy, FROM, probe.buffer, regions.len() as u32, regions.as_ptr());
                let to_cpu = vk::MemoryBarrier { src_access: WRITE, dst_access: vk::ACCESS_HOST_READ_BIT, ..Default::default() };
                (vk.cmd_pipeline_barrier)(c, COPY, vk::PIPELINE_STAGE_HOST_BIT, 0, 1, &to_cpu, 0, null(), 0, null());
                self.barrier(c, copy, [FROM, SHADER], [READ, SHADER_READ], [COPY, SHADE]);
            } else {
                self.barrier(c, copy, [TO, SHADER], [WRITE, SHADER_READ], [COPY, SHADE]);
            }

            let params = game().params(Frame {
                width,
                height,
                decode_srgb: s.decode_srgb,
                encode_srgb: s.encode_srgb,
                bits: if is_packed10(s.copy_format) { 10 } else { 8 },
            });
            // The signal pass fills the picture's part of its texture, the CRT pass the whole image.
            let grid = vk::Extent2D { width: params.grid[0], height: params.grid[1] };
            let passes = [(o.signal_pass, o.signal_pipeline), (o.crt_pass, o.crt_pipeline)];
            let signal = (slot.signal_framebuffer, grid, slot.copy.set, (&raw const params.signal).cast::<c_void>());
            let crt = (slot.framebuffer, s.extent, slot.signal.set, (&raw const params.crt).cast::<c_void>());
            for ((render_pass, pipeline), (framebuffer, extent, set, constants)) in passes.into_iter().zip([signal, crt]) {
                let area = vk::Rect2D { offset: [0, 0], extent };
                let (width, height) = (extent.width as f32, extent.height as f32);
                let viewport = vk::Viewport { x: 0.0, y: 0.0, width, height, min_depth: 0.0, max_depth: 1.0 };
                let begin = vk::RenderPassBeginInfo { render_pass, framebuffer, area, ..Default::default() };
                (vk.cmd_begin_render_pass)(c, &begin, vk::SUBPASS_CONTENTS_INLINE);
                (vk.cmd_bind_pipeline)(c, vk::PIPELINE_BIND_POINT_GRAPHICS, pipeline);
                (vk.cmd_bind_descriptor_sets)(c, vk::PIPELINE_BIND_POINT_GRAPHICS, o.layout, 0, 1, &set, 0, null());
                (vk.cmd_push_constants)(c, o.layout, vk::SHADER_STAGE_FRAGMENT_BIT, 0, 128, constants);
                (vk.cmd_set_viewport)(c, 0, 1, &viewport);
                (vk.cmd_set_scissor)(c, 0, 1, &area);
                (vk.cmd_draw)(c, 3, 1, 0, 0);
                (vk.cmd_end_render_pass)(c);
            }
            if let Some((pool, first)) = queries {
                (vk.cmd_write_timestamp)(c, vk::PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, pool, first + 1);
            }
            check((vk.end_command_buffer)(c))
        }
    }

    /// Makes the slot's probe buffer if it has none. False when there is no memory the CPU can read.
    fn make_probe(&self, size: vk::Extent2D, slot: &mut Slot) -> bool {
        if slot.probe.is_some() {
            return true;
        }
        let (d, vk) = (self.device, &self.vk);
        let info = vk::BufferCreateInfo {
            size: probe_len(size) as u64 * 4,
            usage: vk::BUFFER_USAGE_TRANSFER_DST_BIT,
            ..Default::default()
        };
        let mut buffer = vk::Buffer::default();
        let mut memory = vk::DeviceMemory::default();
        let mut data = null_mut();
        let mut need = vk::MemoryRequirements::default();
        // SAFETY: every structure outlives its call; what was made goes again when a step fails.
        unsafe {
            if (vk.create_buffer)(d, &info, null(), &mut buffer) != vk::SUCCESS {
                return false;
            }
            (vk.get_buffer_memory_requirements)(d, buffer, &mut need);
            let kind = vk::MEMORY_PROPERTY_HOST_VISIBLE_BIT | vk::MEMORY_PROPERTY_HOST_COHERENT_BIT;
            let made = self.allocate(&need, &[kind]).and_then(|m| {
                memory = m;
                check((vk.bind_buffer_memory)(d, buffer, memory, 0))?;
                check((vk.map_memory)(d, memory, 0, vk::WHOLE_SIZE, 0, &mut data))
            });
            if made.is_err() || data.is_null() {
                (vk.destroy_buffer)(d, buffer, null());
                (vk.free_memory)(d, memory, null());
                return false;
            }
        }
        slot.probe = Some(Probe { buffer, memory, data: data.cast() });
        true
    }
}

/// Pixels in a probe: `PROBE_LINES` columns, then as many rows.
fn probe_len(size: vk::Extent2D) -> usize {
    PROBE_LINES * (size.width as usize + size.height as usize)
}

fn probe_regions(width: u32, height: u32) -> [vk::BufferImageCopy; 2 * PROBE_LINES] {
    let rows_at = PROBE_LINES as u64 * u64::from(height);
    std::array::from_fn(|i| {
        let line = i % PROBE_LINES;
        let (first_pixel, offset, extent) = if i < PROBE_LINES {
            let x = probe_pos(line, width) as i32;
            (line as u64 * u64::from(height), vk::Offset3D { x, y: 0, z: 0 }, vk::Extent3D { width: 1, height, depth: 1 })
        } else {
            let y = probe_pos(line, height) as i32;
            let at = rows_at + line as u64 * u64::from(width);
            (at, vk::Offset3D { x: 0, y, z: 0 }, vk::Extent3D { width, height: 1, depth: 1 })
        };
        vk::BufferImageCopy { buffer_offset: first_pixel * 4, image: COLOR_LAYER, offset, extent, ..Default::default() }
    })
}

/// A finished probe: the brightness of its lines goes to the bar finder.
fn read_probe(s: &Pictures, slot: &Slot, levels: &mut Vec<u8>) {
    let Some(probe) = &slot.probe else { return };
    let packed10 = is_packed10(s.copy_format);
    // SAFETY: the buffer has this many pixels, and the slot's fence says that the GPU is done writing them.
    let pixels = unsafe { std::slice::from_raw_parts(probe.data, probe_len(s.extent)) };
    levels.clear();
    levels.extend(pixels.iter().map(|px| if packed10 { level10(*px) } else { level8(px.to_le_bytes()) }));
    let (cols, rows) = levels.split_at(PROBE_LINES * s.extent.height as usize);
    game().feed_probe(s.extent.width, s.extent.height, cols, rows);
}
