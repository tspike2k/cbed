//------------------------------------------------------------------------------
// Authors:   tspike (github.com/tspike2k)
// Copyright: Copyright (c) 2026
// License:   Boost Software License 1.0 (https://www.boost.org/LICENSE_1_0.txt)
//------------------------------------------------------------------------------

/*
NOTE: This code is based on the following resource:
https://vulkan-tutorial.com/
https://www.howtovulkan.com/
*/

/*
TODO:
    - Greatly improve our cleanup code. Figure out how best to handle cleanup of resources
    on early exit. Or maybe do away with early exit entirely? We could do the old C way of
    "goto" an error label. If only C had defer, this would actually be quite easy.
    - Follow the "Swap chain recreation" section.
    - Follow the "Staging buffer" chapter.
    - Rather than require anisotropy (in vulkan__test_physical_device), we could disable filtering
    if the card doesn't support it by setting the following in VkSamplerCreateInfo:
        .anisotropyEnable = VK_FALSE;
        .maxAnisotropy = 1.0f;
    - Enable "Best Practice Validation" (https://vulkan.lunarg.com/doc/view/1.4.304.0/linux/best_practices.html)

*/

#include "vulkan.h"
#include "files.h" // TODO: This is only to load the test shader.

/*#define Vulkan__Target_API_Version VK_API_VERSION_1_3*/
#define Vulkan__Target_API_Version VK_API_VERSION_1_1 // NOTE: We need at least 1.1 for VkPhysicalDeviceProperties2

// This determines the way images are presented to the screen. This is appearently Vsync mode
// and should be usable on all devices that support Vulkan.
// https://www.howtovulkan.com/#swapchain
#define Vulkan__Target_Present_Mode VK_PRESENT_MODE_FIFO_KHR

// Simple aliases to make attribute formats more intuitive.
#define Vulkan__Format_Vec2 VK_FORMAT_R32G32_SFLOAT
#define Vulkan__Format_Vec3 VK_FORMAT_R32G32B32_SFLOAT
#define Vulkan__Format_Vec4 VK_FORMAT_R32G32B32A32_SFLOAT

// TODO: According to https://www.howtovulkan.com/#swapchain, this pairing of surface format and
// colorspace should be availible on all Vulkan capable devices. However, this is the only
// place I've seen that says this, so I can't confirm. See if we can find proof of this
// somewhere.
/*#define Vulkan__Target_Surface_Format VK_FORMAT_B8G8R8A8_SRGB*/
#define Vulkan__Target_Surface_Format VK_FORMAT_B8G8R8A8_SRGB
#define Vulkan__Target_Surface_Colorspace VK_COLORSPACE_SRGB_NONLINEAR_KHR

#define Vulkan__Frames_In_Flight 2

typedef struct{
    VkInstance       instance;
    VkPhysicalDevice physical_device;
    VkSurfaceKHR     surface;
    VkDevice         device;
    VkQueue          graphics_queue;
    u32              queue_family_index;

    VkPipelineLayout pipeline_layout;
    VkPipeline       graphics_pipeline;
    VkRenderPass     render_pass;

    VkDescriptorPool      descriptor_pool;
    VkDescriptorSetLayout descriptor_set_layout;
    VkDescriptorSet       descriptor_sets[Vulkan__Frames_In_Flight];

    VkCommandPool   command_pool;
    u32             frame_index;
    VkCommandBuffer command_buffers[Vulkan__Frames_In_Flight];
    VkSemaphore     semaphores_image_available[Vulkan__Frames_In_Flight];
    VkSemaphore    *semaphores_render_done; // This is the length of swapchain_images_count
    VkFence         fences_frame_in_flight[Vulkan__Frames_In_Flight];
    Vulkan_Buffer   uniform_buffers[Vulkan__Frames_In_Flight];
    Vulkan_Image    depth_image;

    VkSampler       texture_sampler;

    Vulkan_Buffer   vertex_buffer;
    Vulkan_Buffer   index_buffer;
    VkImage         test_texture;

    VkSwapchainKHR swapchain;
    VkExtent2D     swapchain_extent;
    u32            swapchain_images_count;
    VkImage       *swapchain_images;
    VkImageView   *swapchain_image_views; // Length of swapchain_images_count
    VkFramebuffer *framebuffers;          // Length of swapchain_images_count

    Vulkan_Init_Params init_params; // Client data.
} Vulkan_State;

static Vulkan_State vulkan__state;

// These are the required device extensions. After querying the physical device to ensure they
// are supported, we then use them when creating the logical device (the VkDevice).
const char *vulkan__device_extensions[] = {
    VK_KHR_SWAPCHAIN_EXTENSION_NAME,
};

#ifdef OS_Linux
#   include <vulkan/vulkan_xlib.h>

    // Target instance extensions
    const char* vulkan__instance_extensions[] = {
        "VK_KHR_surface",
        VK_KHR_XLIB_SURFACE_EXTENSION_NAME,
    };

    const char* vulkan__instance_extensions_debug[] = {
        "VK_KHR_surface",
        VK_KHR_XLIB_SURFACE_EXTENSION_NAME,
        VK_EXT_DEBUG_UTILS_EXTENSION_NAME
    };

    static bool vulkan__init_surface(){
        Vulkan_State *s = &vulkan__state;
        Vulkan_Init_Params *params = &s->init_params;

        VkXlibSurfaceCreateInfoKHR surface_info = {
            .sType = VK_STRUCTURE_TYPE_XLIB_SURFACE_CREATE_INFO_KHR,
            // .flags = ???, // TODO: What flags? Do we need to set flags?
            .dpy    = params->xlib_display,
            .window = params->xlib_window,
        };

        if(vkCreateXlibSurfaceKHR(s->instance, &surface_info, NULL, &s->surface) != VK_SUCCESS){
            fmt_msg_puts("ERROR: Unable to create Vulkan surface.\n");
            return false;
        }

        return true;
    }
#endif

static VKAPI_ATTR VkBool32 VKAPI_CALL vulkan__debug_msg_callback(
    VkDebugUtilsMessageSeverityFlagBitsEXT severity,
    VkDebugUtilsMessageTypeFlagBitsEXT type,
    const VkDebugUtilsMessengerCallbackDataEXT *callback_data,
    void *user_data
){
    fmt_msg_puts(callback_data->pMessage);
    fmt_msg_puts("\n");

    return VK_FALSE;
}

static VkCommandBuffer vulkan__begin_blocking_commands(void){
    Vulkan_State *s = &vulkan__state;

    VkCommandBufferAllocateInfo alloc_info = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
        .commandPool = s->command_pool,
        .commandBufferCount = 1
    };

    VkCommandBuffer result = NULL;
    if(vkAllocateCommandBuffers(s->device, &alloc_info, &result) != VK_SUCCESS){
        fmt_msg_puts("ERROR: Unable to allocate Vulkan command buffer.\n");
        return NULL;
    }

    VkCommandBufferBeginInfo begin_info = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
    };

    if(vkBeginCommandBuffer(result, &begin_info) != VK_SUCCESS){
        fmt_msg_puts("ERROR: Unable to begin Vulkan command buffer.\n");
        vkFreeCommandBuffers(s->device, s->command_pool, 1, &result);
        return NULL;
    }

    return result;
}

static void vulkan__end_blocking_commands(VkCommandBuffer command_buffer){
    Vulkan_State *s = &vulkan__state;

    vkEndCommandBuffer(command_buffer);

    VkSubmitInfo submit_info = {
        .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
        .commandBufferCount = 1,
        .pCommandBuffers = &command_buffer,
    };
    vkQueueSubmit(s->graphics_queue, 1, &submit_info, VK_NULL_HANDLE);

    vkQueueWaitIdle(s->graphics_queue);
    vkFreeCommandBuffers(s->device, s->command_pool, 1, &command_buffer);
}

static void vulkan__copy_buffer_to_image(VkBuffer buffer, VkImage image, u32 width, u32 height){
    VkCommandBuffer command_buffer = vulkan__begin_blocking_commands();

    VkBufferImageCopy copy_info = {
        .bufferOffset = 0,
        .bufferRowLength = 0,
        .bufferImageHeight = 0,
        .imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
        .imageSubresource.mipLevel = 0,
        .imageSubresource.baseArrayLayer = 0,
        .imageSubresource.layerCount = 1,
        .imageOffset = {0, 0, 0},
        .imageExtent = {
            width,
            height,
            1
        },
    };

    vkCmdCopyBufferToImage(
        command_buffer, buffer, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        1, &copy_info
    );

    vulkan__end_blocking_commands(command_buffer);
}

static void vulkan__copy_buffer(VkBuffer src, VkBuffer dest, VkDeviceSize bytes){
    VkCommandBuffer command_buffer = vulkan__begin_blocking_commands();

    VkBufferCopy copy_info = {
        .size = bytes
    };

    vkCmdCopyBuffer(command_buffer, src, dest, 1, &copy_info);
    vulkan__end_blocking_commands(command_buffer);
}

static void transition_image_layout(VkImage image, VkFormat format, VkImageLayout src_layout,
VkImageLayout dest_layout){
    VkCommandBuffer command_buffer = vulkan__begin_blocking_commands();

    VkImageMemoryBarrier barrier = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .oldLayout = src_layout,
        .newLayout = dest_layout,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,

        .image = image,
        .subresourceRange = {
            .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
            .baseMipLevel = 0,
            .levelCount = 1,
            .baseArrayLayer = 0,
            .layerCount = 1,
        },

        .srcAccessMask = 0, // TODO
        .dstAccessMask = 0, // TODO
    };

    VkPipelineStageFlags src_stage;
    VkPipelineStageFlags dest_stage;
    if(src_layout  == VK_IMAGE_LAYOUT_UNDEFINED
    && dest_layout == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL){
        barrier.srcAccessMask = 0;
        barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        src_stage = VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
        dest_stage = VK_PIPELINE_STAGE_TRANSFER_BIT;
    }
    else if(src_layout == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL
    &&     dest_layout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL) {
        barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        src_stage = VK_PIPELINE_STAGE_TRANSFER_BIT;
        dest_stage = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
    }
    else {
        assert(0);
    }


    vkCmdPipelineBarrier(command_buffer, src_stage, dest_stage, 0, 0, NULL, 0, NULL, 1, &barrier);

    vulkan__end_blocking_commands(command_buffer);
}

static bool vulkan__device_supports_required_extensions(VkPhysicalDevice device){
    bool supported = false;

    // These are the extensions the physical device must support in order for this Vulkan
    // code to operate correctly.

    const char **extensions = vulkan__device_extensions;
    u32 extension_count     = Array_Len(vulkan__device_extensions);

    u32 props_count;
    if(vkEnumerateDeviceExtensionProperties(device, NULL, &props_count, NULL) == VK_SUCCESS
    && props_count){
        // TODO: I'm not a big fan of using malloc/free here. We should probably pass vulkan_init
        // a scratch buffer at the very least and allocate from it.
        VkExtensionProperties *props = malloc(sizeof(VkExtensionProperties) * props_count);
        if(vkEnumerateDeviceExtensionProperties(device, NULL, &props_count, props) == VK_SUCCESS){
            for_count(u32, prop_index, props_count){
                const char *src_ext_name = props[prop_index].extensionName;

                for_count(u32, extension_index, extension_count){
                    const char *target_ext_name = extensions[extension_index];

                    // If the extension is supported, remove it from our array of extensions to
                    // check for. If the array is empty when we're done, all extensions are
                    // supported.
                    // This is adapted from vulkan-tutorial.com, which used an std::set for this.
                    if(strcmp(src_ext_name, target_ext_name) == 0){
                        extensions[extension_index] = extensions[extension_count-1];
                        extension_count--;
                        break;
                    }
                }
            }

            supported = extension_count == 0;
        }

        free(props);
    }
    return supported;
}

static bool vulkan__test_physical_device(VkPhysicalDevice device, VkPhysicalDeviceProperties2 *props, u32 *queue_family_index){
    Vulkan_State *s = &vulkan__state;

    bool is_valid_device = false;
    if(vulkan__device_supports_required_extensions(device)){
        // Check to see if the physical device meets our requirements.
        *props = (VkPhysicalDeviceProperties2){.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
        vkGetPhysicalDeviceProperties2(device, props);

        VkPhysicalDeviceFeatures2 features2 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
        vkGetPhysicalDeviceFeatures2(device, &features2);
        VkPhysicalDeviceFeatures *features = &features2.features;

        if(features->samplerAnisotropy
        && props->properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU
        && props->properties.apiVersion >= Vulkan__Target_API_Version){
            // Check to see if the device has a valid queue family. If it does, return it though
            // the queue_family_index parameter.
            u32 queue_families_count = 0;
            vkGetPhysicalDeviceQueueFamilyProperties2(device, &queue_families_count, NULL);
            if(queue_families_count > 0){
                VkQueueFamilyProperties2 queue_families[queue_families_count];
                for_count(u32, i, queue_families_count){
                    queue_families[i] = (VkQueueFamilyProperties2){
                        .sType = VK_STRUCTURE_TYPE_QUEUE_FAMILY_PROPERTIES_2,
                    };
                }

                vkGetPhysicalDeviceQueueFamilyProperties2(device, &queue_families_count, queue_families);
                for_count(u32, i, queue_families_count){
                    VkBool32 can_present = VK_FALSE;
                    if(vkGetPhysicalDeviceSurfaceSupportKHR(device, i, s->surface, &can_present) != VK_SUCCESS){
                        can_present = VK_FALSE; // NOTE: Sanity check
                    }

                    VkQueueFamilyProperties2 *p = &queue_families[i];
                    if((p->queueFamilyProperties.queueFlags & VK_QUEUE_GRAPHICS_BIT) && can_present){
                        *queue_family_index = i;
                        is_valid_device = true;
                        break;
                    }
                }
            }
        }
    }

    //
    // Check to make sure the physical device supports the features we require.
    //
#if 0
    VkPhysicalDeviceVulkan13Features features_1_3 = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES,
    };
	VkPhysicalDeviceVulkan12Features features_1_2 = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES,
        .pNext = &features_1_3
    };
	VkPhysicalDeviceFeatures2 features = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2,
        .pNext = &features_1_2
    };

	vkGetPhysicalDeviceFeatures2(device, &features);
    bool supports_features = features_1_3.dynamicRendering
                      && features_1_3.synchronization2
                      && features_1_2.timelineSemaphore
                      && features.samplerAnisotropy;

#else
    bool supports_features = true;
#endif

    bool result = is_valid_device && supports_features;
    return result;
}

static bool vulkan__find_memory_type_index(u32 type_bits, VkMemoryPropertyFlags prop_flags, u32 *memory_index){
    Vulkan_State *s = &vulkan__state;

    VkPhysicalDeviceMemoryProperties properties;
    vkGetPhysicalDeviceMemoryProperties(s->physical_device, &properties); // TODO: Can this fail?

    bool result = false;
    for_count(u32, i, properties.memoryTypeCount){
        if(type_bits & (1 << i)
        && (properties.memoryTypes[i].propertyFlags & prop_flags) == prop_flags){
            result = true;
            *memory_index = i;
            break;
        }
    }

    return result;
}

static bool vulkan__create_image(u32 width, u32 height, VkFormat format, VkImageTiling tiling,
VkImageUsageFlags usage, VkMemoryPropertyFlags properties, Vulkan_Image *image){
    Vulkan_State *s = &vulkan__state;

    // _TRANSFER_DST_BIT means allows us to upload the pixels data to the image.
    // _SAMPLED_BIT means we'll be using this image as a texture that will be sampled by a shader.
    // _SHARING_MODE_EXCLUSIVE means this image will only be accessed by a single queue family.
    VkImageCreateInfo image_cinfo = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .imageType = VK_IMAGE_TYPE_2D,
        .format    = format,
        .tiling    = tiling,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
        .sharingMode   = VK_SHARING_MODE_EXCLUSIVE,
        .samples = VK_SAMPLE_COUNT_1_BIT,

        .usage = usage,
        .extent.width  = width,
        .extent.height = height,
        .extent.depth = 1,
        .mipLevels    = 1,
        .arrayLayers  = 1,
    };

    if(vkCreateImage(s->device, &image_cinfo, NULL, &image->image) != VK_SUCCESS){
        fmt_msg_puts("ERROR: Unable to create image from pixels.\n");
        return false;
    }

    VkMemoryRequirements memory_requirements;
    vkGetImageMemoryRequirements(s->device, image->image, &memory_requirements); // TODO: Can this fail?

    u32 memory_type_index;
    if(!vulkan__find_memory_type_index(memory_requirements.memoryTypeBits, properties, &memory_type_index)){
        fmt_msg_puts("ERROR: Unable to find Vulkan memory type index for image.\n");
        return false;
    }

    VkMemoryAllocateInfo alloc_info = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
        .allocationSize  = memory_requirements.size,
        .memoryTypeIndex = memory_type_index
    };

    if(vkAllocateMemory(s->device, &alloc_info, NULL, &image->memory) != VK_SUCCESS){
        fmt_msg_puts("ERROR: Vulkan unable to allocate memory for image.\n");
        return false;
    }

    vkBindImageMemory(s->device, image->image, image->memory, 0);
    return true;
}

static VkImageView vulkan__create_image_view(VkImage image, VkFormat format, VkImageAspectFlags aspect_flags){
    Vulkan_State *s = &vulkan__state;

    VkImageViewCreateInfo view_cinfo = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
        .image = image,
        .viewType = VK_IMAGE_VIEW_TYPE_2D,
        .format = format,
        .subresourceRange = {
            .aspectMask = aspect_flags,
            .baseMipLevel = 0,
            .levelCount = 1,
            .baseArrayLayer = 0,
            .layerCount = 1,
        },
    };

    VkImageView result = NULL;
    if(vkCreateImageView(s->device, &view_cinfo, NULL, &result) != VK_SUCCESS){
        fmt_msg_puts("ERROR: Unable to create Vulkan image view.\n");
    }
    return result;
}

// TODO: We also need a vulkan__destroy_swapchain function.
static bool vulkan__create_swapchain(u32 target_w, u32 target_h){
    Vulkan_State *s = &vulkan__state;

    VkSurfaceCapabilitiesKHR surface_capabilities;
    if(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(s->physical_device, s->surface, &surface_capabilities) != VK_SUCCESS){
        fmt_msg_puts("ERROR: Unable to query surface capabilities of Vulkan physical device.\n");
        return false;
    }

    VkExtent2D swapchain_extent = surface_capabilities.currentExtent;
    if(swapchain_extent.width == 0xFFFFFFFF){
        // NOTE: This is an odd Wayland design decision. If the surface capability extents are
        // 0xFFFFFFFF, then the swapchain needs its own extents set to the size of the window.
        // As a window manager, you'd think Wayland would know the window extents and pass that
        // to us, but I guess it needs our help here.
        swapchain_extent = (VkExtent2D){target_w, target_h};
    }

    // TODO: Some tutorials say we should use less. Should we? Two is double buffering, right?
    // Why would we want more than that? Or is this the queue that Vsync will block on once
    // it's full?
    u32 min_image_count = surface_capabilities.minImageCount;

    // TODO: Should we query supported color formats and colorspaces and pick one?
    // vkGetPhysicalDeviceSurfaceFormatsKHR

    VkSwapchainCreateInfoKHR swapchain_creat_info = {
        .sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR,
        .surface = s->surface,
        .minImageCount = min_image_count,
        .imageFormat = Vulkan__Target_Surface_Format,
        .imageColorSpace = Vulkan__Target_Surface_Colorspace,
        .imageExtent = swapchain_extent,
        .imageArrayLayers = 1,
        .imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT,
        .compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR,
        .presentMode = Vulkan__Target_Present_Mode,
        .clipped = VK_TRUE,
        .oldSwapchain = VK_NULL_HANDLE,

        // Investigate which preTransform to use. The two tutorials differ on their choice.
        /*.preTransform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR,*/
        .preTransform = surface_capabilities.currentTransform,
    };

    s->swapchain_extent = swapchain_extent;

    if(vkCreateSwapchainKHR(s->device, &swapchain_creat_info, NULL, &s->swapchain) != VK_SUCCESS){
        // TODO: Give some ideas as to what sort of formats we were questing? Would that help
        // a user?
        fmt_msg_puts("ERROR: Unable to create Vulkan swapchain.\n");
        return false;
    }

    if(vkGetSwapchainImagesKHR(s->device, s->swapchain, &s->swapchain_images_count, NULL) != VK_SUCCESS){
        fmt_msg_puts("ERROR: Unable to get Vulkan swapchain images count.\n");
        return false;
    }

    // TODO: malloc is about the only thing I can think of to do here. Can we tell Vulkan what
    // our maximum images count can be and use a fixed buffer instead?
    s->swapchain_images = malloc(sizeof(VkImage)*s->swapchain_images_count);
    if(vkGetSwapchainImagesKHR(s->device, s->swapchain, &s->swapchain_images_count, s->swapchain_images) != VK_SUCCESS){
        fmt_msg_puts("ERROR: Unable to get Vulkan swapchain images.\n");
        return false;
    }

    s->swapchain_image_views = malloc(sizeof(VkImageView)*s->swapchain_images_count);
    for_count(u32, i, s->swapchain_images_count){
        s->swapchain_image_views[i] = vulkan__create_image_view(
            s->swapchain_images[i],
            Vulkan__Target_Surface_Format,
            VK_IMAGE_ASPECT_COLOR_BIT
        );
    }

    VkSemaphoreCreateInfo semaphore_cinfo = {
        .sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO
    };

    // By using the VK_FENCE_CREATE_SIGNALED_BIT, we start the fence in the signalled state.
    // This means our first attempt to wait on the fence will return immediately. Since
    // our fence_frame_in_flight signals when a frame is finished, attempting to wait
    // on this fence before any frame have been drawn will make us wait eternally. By
    // starting the fence in the signalled state, we avoid this problem.
    VkFenceCreateInfo fence_cinfo = {
        .sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO,
        .flags = VK_FENCE_CREATE_SIGNALED_BIT
    };


    for_count(u32, i, Vulkan__Frames_In_Flight){
        if(vkCreateFence(s->device, &fence_cinfo, NULL, &s->fences_frame_in_flight[i]) != VK_SUCCESS){
            fmt_msg_puts("ERROR: Unable to cerate Vulkan fence.\n");
        }

        if(vkCreateSemaphore(s->device, &semaphore_cinfo, NULL, &s->semaphores_image_available[i]) != VK_SUCCESS){
            fmt_msg_puts("ERROR: Unable to cerate Vulkan semaphore.\n");
            return false;
        }
    }

    // TODO: These will need to be freed/recreated when rectreating the swapchain
    s->semaphores_render_done = malloc(s->swapchain_images_count*sizeof(VkSemaphore));
    for_count(u32, i, s->swapchain_images_count){
        if(vkCreateSemaphore(s->device, &semaphore_cinfo, NULL, &s->semaphores_render_done[i]) != VK_SUCCESS){
            fmt_msg_puts("ERROR: Unable to cerate Vulkan semaphore.\n");
            return false;
        }
    }

    return true;
}

static bool vulkan__create_shader_module(String src, VkShaderModule *module){
    Vulkan_State *s = &vulkan__state;

    // TODO: Does the code pointer need special alignment?
    VkShaderModuleCreateInfo shader_cinfo = {
        .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
        .codeSize = src.size,
        .pCode = (u32*)src.text
    };

    bool success = false;
    if(vkCreateShaderModule(s->device, &shader_cinfo, NULL, module) == VK_SUCCESS){
        success = true;
    }
    else{
        fmt_msg_puts("ERROR: Unable to create Vulkan shader module.\n");
    }

    return success;
}

static void vulkan__destroy_swapchain(){
    Vulkan_State *s = &vulkan__state;

#if 0
    for_count(u32, i, Array_Len(s->semaphore_image_available)){
        vkDestroySemaphore(s->device, s->semaphore_image_available[i], NULL);
    }

    for_count(u32, i, Array_Len(s->fences_frame_in_flight)){
        vkDestroyFence(s->device, s->fences_frame_in_flight[i], NULL);
    }

    if(s->semaphores_render_done){
        // TODO: These will need to be freed/recreated when rectreating the swapchain
        for_count(u32, i, s->swapchain_images_count){
            vkDestroySemaphore(s->device, s->semaphores_render_done[i], NULL);
        }
        free(s->semaphores_render_done);
        s->semaphores_render_done = NULL;
    }
#endif

    if(s->swapchain_image_views){
        // TODO: What if not all the image views were initialized?
        for_count(u32, i, s->swapchain_images_count){
            vkDestroyImageView(s->device, s->swapchain_image_views[i], NULL);
        }

        free(s->swapchain_image_views);
        s->swapchain_image_views = NULL;
    }

    if(s->swapchain){
        vkDestroySwapchainKHR(s->device, s->swapchain, NULL);
    }
}

static bool vulkan__create_buffer(Vulkan_Buffer *buffer, VkBufferUsageFlags usage, VkMemoryPropertyFlags properties, u32 size){
    Vulkan_State *s = &vulkan__state;

    buffer->mapped_ptr = NULL;

    VkBufferCreateInfo vertex_buffer_cinfo = {
        .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
        .size = size,
        .usage = usage,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
    };

    if(vkCreateBuffer(s->device, &vertex_buffer_cinfo, NULL, &buffer->handle) != VK_SUCCESS){
        fmt_msg_puts("ERROR: Unable to create Vulkan vertex buffer\n");
        return false;
    }

    VkMemoryRequirements mem_requirements;
    vkGetBufferMemoryRequirements(s->device, buffer->handle, &mem_requirements); // TODO: Can this fail?

    u32 memory_type_index;
    if(!vulkan__find_memory_type_index(mem_requirements.memoryTypeBits, properties, &memory_type_index)){
        fmt_msg_puts("ERROR: Unable to find Vulkan memory type index.\n");
        return false;
    }

    VkMemoryAllocateInfo alloc_info = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
        .allocationSize = mem_requirements.size,
        .memoryTypeIndex = memory_type_index,
    };

    if(vkAllocateMemory(s->device, &alloc_info, NULL, &buffer->memory) != VK_SUCCESS){
        fmt_msg_puts("ERROR: Unable to allocate memory for Vulkan vertex buffer.\n");
        return false;
    }

    vkBindBufferMemory(s->device, buffer->handle, buffer->memory, 0); // TODO: Can this fail?
    return true;
}

static void vulkan__map_buffer(Vulkan_Buffer *buffer){
    Vulkan_State *s = &vulkan__state;
    vkMapMemory(s->device, buffer->memory, 0, VK_WHOLE_SIZE, 0, &buffer->mapped_ptr);
}

static void vulkan__unmap_buffer(Vulkan_Buffer *buffer){
    Vulkan_State *s = &vulkan__state;
    vkUnmapMemory(s->device, buffer->memory);
    buffer->mapped_ptr = NULL;
}

static void vulkan__destroy_buffer(Vulkan_Buffer *buffer){
    Vulkan_State *s = &vulkan__state;

    if(buffer->mapped_ptr){
        vulkan__unmap_buffer(buffer);
        buffer->mapped_ptr = NULL;
    }

    vkDestroyBuffer(s->device, buffer->handle, NULL);
    vkFreeMemory(s->device, buffer->memory, NULL);
}

static VkFormat vulkan__find_supported_image_format(VkFormat *test_formats, u32 test_formats_count,
VkImageTiling tiling, VkFormatFeatureFlags features){
    Vulkan_State *s = &vulkan__state;

    VkFormat result = VK_FORMAT_UNDEFINED;
    for_count(u32, i, test_formats_count){
        VkFormat format = test_formats[i];

        VkFormatProperties props;
        vkGetPhysicalDeviceFormatProperties(s->physical_device, format, &props);

        if(tiling == VK_IMAGE_TILING_LINEAR
        && (props.linearTilingFeatures & features) == features){
            result = format;
            break;
        }
        else if(tiling == VK_IMAGE_TILING_OPTIMAL
        && (props.optimalTilingFeatures & features) == features){
            result = format;
            break;

        }
    }
    return result;
}

Cbed_API bool vulkan_init(Vulkan_Init_Params *params){
    Vulkan_State *s = &vulkan__state;

    s->init_params = *params;
    /*Buffer *scratch = params->scratch;*/

    //
    // Create a new Vulkan instance
    //
    VkApplicationInfo app_info = {
        .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO,
        .pApplicationName = params->app_name,
        .apiVersion = Vulkan__Target_API_Version
    };

    // TODO: Should we use vkEnumerateInstanceExtensionProperties to make sure the extensions
    // are supported before we try to call vkCreateInstance? It seems rather uneeded.
    VkInstanceCreateInfo instance_cinfo = {
        .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,
        .pApplicationInfo = &app_info,
    };

    const char *validation_layers[] = {
        "VK_LAYER_KHRONOS_validation",
    };

    VkDebugUtilsMessengerCreateInfoEXT debug_callback_cinfo = {
        .sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT,
        .messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_VERBOSE_BIT_EXT
                         | VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT
                         | VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT,
        .messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT
                     | VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT
                     | VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT,
        .pfnUserCallback = vulkan__debug_msg_callback,
    };

#if 1
    // Enable synchonization validation layer. Adapted from the following:
    // https://vulkan.lunarg.com/doc/sdk/1.4.350.0/windows/synchronization_usage.html
    VkBool32 verbose_validation = VK_TRUE;
    VkLayerSettingEXT layer_setting = {
        .pLayerName   = "VK_LAYER_KHRONOS_validation",
        .pSettingName = "validate_sync",
        .type         = VK_LAYER_SETTING_TYPE_BOOL32_EXT,
        .valueCount  = 1,
        .pValues      = &verbose_validation
    };

    VkLayerSettingsCreateInfoEXT layer_settings_cinfo = {
        .sType         = VK_STRUCTURE_TYPE_LAYER_SETTINGS_CREATE_INFO_EXT,
        .settingCount = 1,
        .pSettings     = &layer_setting,
    };

    debug_callback_cinfo.pNext = &layer_settings_cinfo;
#endif

    if(params->debug_mode){
        instance_cinfo.ppEnabledExtensionNames = vulkan__instance_extensions_debug;
        instance_cinfo.enabledExtensionCount   = Array_Len(vulkan__instance_extensions_debug);

        instance_cinfo.ppEnabledLayerNames = validation_layers;
        instance_cinfo.enabledLayerCount   = Array_Len(validation_layers);
        instance_cinfo.pNext = &debug_callback_cinfo;
    }
    else{
        instance_cinfo.ppEnabledExtensionNames = vulkan__instance_extensions;
        instance_cinfo.enabledExtensionCount   = Array_Len(vulkan__instance_extensions);
    }

    if(vkCreateInstance(&instance_cinfo, NULL, &s->instance) != VK_SUCCESS){
        fmt_msg_puts("ERROR: Unable to create Vulkan instance.\n");
        return false;
    }

    if(!vulkan__init_surface()){
        return false;
    }

    // TODO: Allow player to configure which device to prefer. By index? By name?
    s->physical_device = VK_NULL_HANDLE;

    u32 physical_device_count;
    if(vkEnumeratePhysicalDevices(s->instance, &physical_device_count, NULL) == VK_SUCCESS
    && physical_device_count){
        VkPhysicalDevice devices[physical_device_count];
        VkPhysicalDeviceProperties2 properties;

        if(vkEnumeratePhysicalDevices(s->instance, &physical_device_count, devices) == VK_SUCCESS){
            for_count(u32, device_index, physical_device_count){
                VkPhysicalDevice device = devices[device_index];

                // TODO: vulkan-tutorial.com sugests ranking physical devices based on their
                // specs and chooing the best one. We should probably do this.
                u32 queue_family_index;
                if(vulkan__test_physical_device(device, &properties, &queue_family_index)){
                    const char *device_name = properties.properties.deviceName;
                    fmt_msg("Target Vulkan physical device[{0}]: {1}\n", fmt_i(device_index), fmt_cstr(device_name));
                    s->physical_device = device;
                    s->queue_family_index = queue_family_index;
                }
            }
        }
    }

    if(s->physical_device == VK_NULL_HANDLE){
        fmt_msg_puts("ERROR: Unable to get physical Vulkan device.\n");
        return false;
    }

    // Now request the device feature we need.
#if 0
	VkPhysicalDeviceVulkan13Features device_features_1_3 = {
		.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES,
		.synchronization2 = VK_TRUE, // Better synchronization features
		.dynamicRendering = VK_TRUE, // Removed the need for the old render pass use
	};
    VkPhysicalDeviceVulkan12Features device_features_1_2 = {
		.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES,
		.pNext = &device_features_1_3,
		.timelineSemaphore = VK_TRUE
	};
    VkPhysicalDeviceFeatures2 device_features = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2,
        .pNext = &device_features_1_2
    };
#else
    // TODO: Is this the right place to request features of this type?
    VkPhysicalDeviceFeatures device_features = {
        .samplerAnisotropy = VK_TRUE,
    };
#endif

    float queue_priority[] = {1.0f};
	VkDeviceQueueCreateInfo queue_cinfo = {
		.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
		.queueFamilyIndex = s->queue_family_index,
		.queueCount = Array_Len(queue_priority),
		.pQueuePriorities = queue_priority
	};

    /*VkPhysicalDeviceFeatures device_features = {};*/

    VkDeviceCreateInfo device_cinfo = {
        .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,
        .pQueueCreateInfos = &queue_cinfo,
        .queueCreateInfoCount = 1,
        .pEnabledFeatures = &device_features, // TODO: Should we use this or pNext?

        /*.pNext = &device_features,*/

        .ppEnabledExtensionNames = vulkan__device_extensions,
        .enabledExtensionCount   = Array_Len(vulkan__device_extensions)
    };

    if(vkCreateDevice(s->physical_device, &device_cinfo, NULL, &s->device) != VK_SUCCESS){
        fmt_msg_puts("ERROR: Unable to create Vulkan logical device.\n");
        return false;
    }

    // TODO: Can this fail? What is the value of s->device_queue on failure?
    vkGetDeviceQueue(s->device, s->queue_family_index, 0, &s->graphics_queue);

    if(!vulkan__create_swapchain(params->window_width, params->window_height)){
        return false;
    }

    //
    // Setup descriptor set layout
    //

    VkDescriptorSetLayoutBinding bindings[2] = {
        // UBO bindings
        {
            .stageFlags = VK_SHADER_STAGE_VERTEX_BIT,
            .binding = 0,
            .descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
            .descriptorCount = 1,
        },

        // Combine image sampler bindings
        {
            .binding = 1,
            .descriptorCount = 1,
            .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT,
        }
    };

    VkDescriptorSetLayoutCreateInfo layout_cinfo = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .bindingCount = Array_Len(bindings),
        .pBindings = bindings,
    };

    if(vkCreateDescriptorSetLayout(s->device, &layout_cinfo, NULL, &s->descriptor_set_layout) != VK_SUCCESS){
        fmt_msg_puts("ERROR: Unable to create Vulkan descriptor set layout.\n");
        return false;
    }

    //
    // Pipeline creation
    //

    // TODO: Use a temp buffer!
    String vert_source = file_read_into_memory("./bin/vulkan_test_vert.spv", s->init_params.memory);
    String frag_source = file_read_into_memory("./bin/vulkan_test_frag.spv", s->init_params.memory);

    // TODO: All shader modules need to be explicitly freed. This complicates our cleanup
    // code.
    VkShaderModule vert_module;
    VkShaderModule frag_module;
    vulkan__create_shader_module(vert_source, &vert_module);
    vulkan__create_shader_module(frag_source, &frag_module);

    VkPipelineShaderStageCreateInfo shader_stages_cinfo[] = {
        {
            .sType  = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
            .stage = VK_SHADER_STAGE_VERTEX_BIT,
            .module = vert_module,
            .pName = "main",
        },
        {
            .sType  = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
            .stage = VK_SHADER_STAGE_FRAGMENT_BIT,
            .module = frag_module,
            .pName = "main",
        }
    };

    VkDynamicState dynamic_state[] = {
        VK_DYNAMIC_STATE_VIEWPORT,
        VK_DYNAMIC_STATE_SCISSOR
    };

    VkPipelineDynamicStateCreateInfo dynamic_state_cinfo = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
        .dynamicStateCount = Array_Len(dynamic_state),
        .pDynamicStates = dynamic_state,
    };

    // Describe vertex attribues
    VkVertexInputAttributeDescription attribute_desc[3] = {
        {
            .binding  = 0,
            .location = 0,
            .format = Vulkan__Format_Vec3,
            .offset = Offset_Of(Vertex, pos),
        },
        {
            .binding  = 0,
            .location = 1,
            .format = Vulkan__Format_Vec3,
            .offset = Offset_Of(Vertex, color),
        },
        {
            .binding  = 0,
            .location = 2,
            .format = Vulkan__Format_Vec2,
            .offset = Offset_Of(Vertex, texture),
        },
    };

    VkVertexInputBindingDescription binding_desc = {
        .binding = 0,
        .stride = sizeof(Vertex),
        .inputRate = VK_VERTEX_INPUT_RATE_VERTEX,
    };

    VkPipelineVertexInputStateCreateInfo vertex_input_cinfo = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,

        .vertexBindingDescriptionCount = 1,
        .pVertexBindingDescriptions = &binding_desc,

        .vertexAttributeDescriptionCount = Array_Len(attribute_desc),
        .pVertexAttributeDescriptions = attribute_desc,
    };

    VkPipelineInputAssemblyStateCreateInfo input_assembly_cinfo = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
        .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
        .primitiveRestartEnable = VK_FALSE
    };

    VkViewport viewport = {
        .x = 0,
        .y = 0,
        .width  = s->swapchain_extent.width,
        .height = s->swapchain_extent.height,
        .minDepth = 0,
        .maxDepth = 1,
    };

    VkRect2D scissor = {
        .offset = {0, 0},
        .extent = s->swapchain_extent
    };

    VkPipelineViewportStateCreateInfo viewport_cinfo = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
        .viewportCount = 1,
        .pViewports    = &viewport,
        .scissorCount = 1,
        .pScissors    = &scissor
    };

    VkPipelineRasterizationStateCreateInfo raster_cinfo = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
        .depthClampEnable = VK_FALSE,
        .polygonMode = VK_POLYGON_MODE_FILL,
        .lineWidth = 1,
        /*.cullMode = VK_CULL_MODE_NONE,*/
        .cullMode = VK_CULL_MODE_BACK_BIT,
        /*.frontFace = VK_FRONT_FACE_CLOCKWISE,*/
        .frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE,
    };

    VkPipelineColorBlendAttachmentState color_blend_attachment = {
        .colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT
                        | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT
    };

    VkPipelineColorBlendStateCreateInfo color_blend_cinfo = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
        .attachmentCount = 1,
        .pAttachments = &color_blend_attachment
    };

    // NOTE: The pipeline layout determines the shader uniforms. It can also be used to define
    // "push constants"
    VkPipelineLayoutCreateInfo pipeline_layout_cinfo = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .setLayoutCount = 1,
        .pSetLayouts = &s->descriptor_set_layout
    };

    if(vkCreatePipelineLayout(s->device, &pipeline_layout_cinfo, NULL, &s->pipeline_layout) != VK_SUCCESS){
        fmt_msg_puts("ERROR: Unable to create Vulkan pipeline layout.\n");
        return false;
    }

    //
    // Create depth buffer image view
    //
    VkFormat preferred_depth_formats[] = {
        VK_FORMAT_D32_SFLOAT, VK_FORMAT_D32_SFLOAT_S8_UINT, VK_FORMAT_D24_UNORM_S8_UINT
    };

    VkFormat depth_format = vulkan__find_supported_image_format(preferred_depth_formats,
        Array_Len(preferred_depth_formats), VK_IMAGE_TILING_OPTIMAL,
        VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT
    );
    if(depth_format == VK_FORMAT_UNDEFINED){
        fmt_msg_puts("ERROR: Vulkan device doesn't support usable depth format.\n");
        return false;
    }

    if(!vulkan__create_image(
        s->swapchain_extent.width, s->swapchain_extent.height,
        depth_format, VK_IMAGE_TILING_OPTIMAL, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT,
        VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, &s->depth_image
    )){
        return false;
    }

    s->depth_image.view = vulkan__create_image_view(
        s->depth_image.image, depth_format, VK_IMAGE_ASPECT_DEPTH_BIT
    );

    //
    // Render pass setup
    //

    // NOTE: If we don't want to clear the surface first, use VK_ATTACHMENT_LOAD_OP_LOAD.
    VkAttachmentLoadOp load_op = VK_ATTACHMENT_LOAD_OP_CLEAR;

    VkAttachmentDescription attachments[] = {
        // Color attachment
        {
            .format = Vulkan__Target_Surface_Format,
            .samples = VK_SAMPLE_COUNT_1_BIT,
            .loadOp = load_op,
            .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
            .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
            .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
            .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
            .finalLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
        },

        // Depth attachment
        {
            .format = depth_format,
            .samples = VK_SAMPLE_COUNT_1_BIT,
            .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
            .storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
            .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
            .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
            .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
            .finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
        }
    };

    // Create subpasses.
    VkAttachmentReference color_attachment_ref = {
        .attachment = 0,
        .layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
    };

    VkAttachmentReference depth_attachment_ref = {
        .attachment = 1,
        .layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
    };

    VkSubpassDescription subpass = {
        .pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS,
        .colorAttachmentCount = 1,
        .pColorAttachments = &color_attachment_ref,
        .pDepthStencilAttachment = &depth_attachment_ref
    };

    VkRenderPassCreateInfo render_pass_cinfo = {
        .sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO,
        .attachmentCount = Array_Len(attachments),
        .pAttachments = attachments,
        .subpassCount = 1,
        .pSubpasses = &subpass,
        // TODO: What's with this dependency stuff? When were we supposed to set this up?
        /*.dependencyCount = 1;*/
        /*.pDependencies = &dependency;*/
    };

    if(vkCreateRenderPass(s->device, &render_pass_cinfo, NULL, &s->render_pass) != VK_SUCCESS){
        fmt_msg_puts("ERROR: Unable to create Vulkan render pass.\n");
        return false;
    }

#if 0
    u32 image_format = Vulkan__Target_Surface_Format;
    VkPipelineRenderingCreateInfo rendering_cinfo = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO,
        .colorAttachmentCount = 1,
        .pColorAttachmentFormats = &image_format,
        /*.depthAttachmentFormat = depthFormat*/
    };
#endif

    VkPipelineMultisampleStateCreateInfo multisample_cinfo = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
        .sampleShadingEnable = VK_FALSE,
        .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT,
        /*.minSampleShading = 1.0f; // Optional*/
        /*.pSampleMask = nullptr; // Optional*/
        /*.alphaToCoverageEnable = VK_FALSE; // Optional*/
        /*.alphaToOneEnable = VK_FALSE; // Optional*/
    };

    VkPipelineDepthStencilStateCreateInfo depth_stencil_cinfo = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO,
        .depthTestEnable = VK_TRUE,
        .depthWriteEnable = VK_TRUE,
        .depthCompareOp = VK_COMPARE_OP_LESS,
    };

    VkGraphicsPipelineCreateInfo pipeline_cinfo = {
        .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
        /*.pNext = &rendering_cinfo,*/
        .stageCount = 2,
        .pStages = shader_stages_cinfo,
        .pVertexInputState = &vertex_input_cinfo,
        .pInputAssemblyState = &input_assembly_cinfo,
        .pViewportState = &viewport_cinfo,
        .pRasterizationState = &raster_cinfo,
        .pMultisampleState = &multisample_cinfo,
        .pDepthStencilState = &depth_stencil_cinfo,
        .pColorBlendState = &color_blend_cinfo,
        .pDynamicState = &dynamic_state_cinfo,
        .layout = s->pipeline_layout,
        .renderPass = s->render_pass,
        .subpass = 0,
    };

    if(vkCreateGraphicsPipelines(s->device, VK_NULL_HANDLE, 1, &pipeline_cinfo, NULL, &s->graphics_pipeline) != VK_SUCCESS){
        fmt_msg_puts("ERROR: Unable to create Vulkan graphics pipelines.\n");
        return false;
    }

    vkDestroyShaderModule(s->device, frag_module, NULL);
    vkDestroyShaderModule(s->device, vert_module, NULL);

    //
    // Create framebuffers
    //

    s->framebuffers = malloc(sizeof(VkFramebuffer) * s->swapchain_images_count);

    for_count(u32, i, s->swapchain_images_count){
        // For now, this is only the color attachment.
        VkImageView attachments[] = {
            s->swapchain_image_views[i],
            s->depth_image.view
        };

        VkFramebufferCreateInfo framebuffer_cinfo = {
            .sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO,
            .renderPass = s->render_pass,
            .attachmentCount = Array_Len(attachments),
            .pAttachments = attachments,
            .width  = s->swapchain_extent.width,
            .height = s->swapchain_extent.height,
            .layers = 1,
        };

        if(vkCreateFramebuffer(s->device, &framebuffer_cinfo, NULL, &s->framebuffers[i]) != VK_SUCCESS){
            fmt_msg_puts("ERROR: Unable to create Vulkan framebuffer.\n");
            return false;
        }
    }

    VkCommandPoolCreateInfo cmd_pool_cinfo ={
        .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
        .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,
        .queueFamilyIndex = s->queue_family_index
    };

    if(vkCreateCommandPool(s->device, &cmd_pool_cinfo, NULL, &s->command_pool) != VK_SUCCESS) {
        fmt_msg_puts("ERROR: Unable to create Vulkan command pool.\n");
        return false;
    }

    VkCommandBufferAllocateInfo cmd_buffer_cinfo = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .commandPool = s->command_pool,
        .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
        .commandBufferCount = Array_Len(s->command_buffers)
    };

    if(vkAllocateCommandBuffers(s->device, &cmd_buffer_cinfo, s->command_buffers) != VK_SUCCESS){
        fmt_msg_puts("ERROR: Unable to create Vulkan command buffer.\n");
        return false;
    }

    //
    // Create uniform buffers
    //

    for_count(u32, i, Array_Len(s->uniform_buffers)){
        Vulkan_Buffer *buffer = &s->uniform_buffers[i];
        if(!vulkan__create_buffer(buffer, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
        sizeof(Shader_Constants))){
            return false;
        }
        vulkan__map_buffer(buffer);
    }

    //
    // Create descriptor pools
    //

    VkDescriptorPoolSize desc_pool_sizes[] = {
        // Uniform buffer
        {
            .type = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
            .descriptorCount = Vulkan__Frames_In_Flight,
        },

        // Combined image sampler
        {
            .type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            .descriptorCount = Vulkan__Frames_In_Flight,
        },
    };

    VkDescriptorPoolCreateInfo desc_pool_cinfo = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
        .poolSizeCount = Array_Len(desc_pool_sizes),
        .pPoolSizes = desc_pool_sizes,
        .maxSets = Vulkan__Frames_In_Flight,
    };

    if(vkCreateDescriptorPool(s->device, &desc_pool_cinfo, NULL, &s->descriptor_pool) != VK_SUCCESS) {
        fmt_msg_puts("ERROR: Failed to create Vulkan descriptor pool.\n");
        return false;
    }

    //
    // Create descriptor sets
    //
    VkDescriptorSetLayout desc_layouts[Vulkan__Frames_In_Flight];
    for_count(u32, i, Array_Len(desc_layouts)){
        desc_layouts[i] = s->descriptor_set_layout;
    }

    VkDescriptorSetAllocateInfo desc_alloc_info = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
        .descriptorPool = s->descriptor_pool,
        .descriptorSetCount = Vulkan__Frames_In_Flight,
        .pSetLayouts = desc_layouts,
    };

    if(vkAllocateDescriptorSets(s->device, &desc_alloc_info, s->descriptor_sets) != VK_SUCCESS) {
        fmt_msg_puts("ERROR: Unable to allocate descriptor sets.\n");
        return false;
    }

    for_count(u32, i, Vulkan__Frames_In_Flight){
        VkDescriptorBufferInfo desc_buffer_info = {
            .buffer = s->uniform_buffers[i].handle,
            .offset = 0,
            .range = sizeof(Shader_Constants),
        };

        VkWriteDescriptorSet descriptor_write = {
            .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
            .dstSet = s->descriptor_sets[i],
            .dstBinding = 0,
            .dstArrayElement = 0,

            .descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
            .descriptorCount = 1,
            .pBufferInfo = &desc_buffer_info,
        };

        vkUpdateDescriptorSets(s->device, 1, &descriptor_write, 0, NULL);
    }

    //
    // Create texture samplers
    //

    VkPhysicalDeviceProperties physical_props = {0};
    vkGetPhysicalDeviceProperties(s->physical_device, &physical_props);

    // TODO: Can we cache this? Should this be user-configurable?
    u32 anisotropy_max = physical_props.limits.maxSamplerAnisotropy;

    VkSamplerCreateInfo sampler_cinfo = {
        .sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
        .magFilter = VK_FILTER_LINEAR,
        .minFilter = VK_FILTER_LINEAR,
        .addressModeU = VK_SAMPLER_ADDRESS_MODE_REPEAT,
        .addressModeV = VK_SAMPLER_ADDRESS_MODE_REPEAT,
        .addressModeW = VK_SAMPLER_ADDRESS_MODE_REPEAT,

        .anisotropyEnable = VK_TRUE,
        .maxAnisotropy = anisotropy_max,

        .borderColor = VK_BORDER_COLOR_INT_OPAQUE_BLACK,

        .mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR,
        .mipLodBias = 0.0f,
        .minLod = 0.0f,
        .maxLod = 0.0f,
    };

    if(vkCreateSampler(s->device, &sampler_cinfo, NULL, &s->texture_sampler) != VK_SUCCESS){
        fmt_msg_puts("ERROR: Unable to create Vulkan texture sampler.\n");
        return false;
    }

    return true;
}

Cbed_API void vulkan_draw_test_mesh(Shader_Constants *constants, Vertex *vertex, u32 vertex_count, u16 *index, u32 index_count, Vulkan_Image texture){
    Vulkan_State *s = &vulkan__state;

    // TODO: HACK! This code is only run once in order to initialize the vertex/index buffers.
    if(!s->vertex_buffer.handle){
        //
        // Create vertex/index buffers
        //

        u32 target_buffer_size = sizeof(Vertex) * vertex_count;

        // NOTE: The use of VK_MEMORY_PROPERTY_HOST_COHERENT_BIT tells Vulkan to bypass things like
        // caching and apply writes to the memory as soon as possible. This can also be done
        // using vkFlushMappedMemoryRanges, which may have better performance.
        if(!vulkan__create_buffer(&s->vertex_buffer, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
            target_buffer_size
        )){
            assert(0);
        }

        // Fill the vertex buffer with data
        vulkan__map_buffer(&s->vertex_buffer);
        memcpy(s->vertex_buffer.mapped_ptr, vertex, target_buffer_size);
        vulkan__unmap_buffer(&s->vertex_buffer);

        u32 index_buffer_size = index_count * sizeof(s16);
        if(!vulkan__create_buffer(&s->index_buffer, VK_BUFFER_USAGE_INDEX_BUFFER_BIT,
            VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT | VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT,
            target_buffer_size
        )){
            assert(0);
        }

        vulkan__map_buffer(&s->index_buffer);
        memcpy(s->index_buffer.mapped_ptr, index, index_buffer_size);
        vulkan__unmap_buffer(&s->index_buffer);

        // Update descriptor sets to use the given texture as a sampler in the shader.
        // This should be safe on the first call since we haven't set any frames into
        // flight just yet.
        for_count(u32, i, Vulkan__Frames_In_Flight){
            VkDescriptorBufferInfo buffer_info = {
                .buffer = s->uniform_buffers[i].handle,
                .offset = 0,
                .range = sizeof(Shader_Constants),
            };

            VkDescriptorImageInfo image_info = {
                .imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                .imageView   = texture.view,
                .sampler     = s->texture_sampler,
            };

            VkWriteDescriptorSet descriptor_writes[2] = {
                // Uniform buffer desciptor
                {
                    .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                    .dstSet = s->descriptor_sets[i],
                    .dstBinding = 0,
                    .dstArrayElement = 0,

                    .descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
                    .descriptorCount = 1,
                    .pBufferInfo = &buffer_info,
                },

                {
                    .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                    .dstSet = s->descriptor_sets[i],
                    .dstBinding = 1,
                    .dstArrayElement = 0,

                    .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                    .descriptorCount = 1,
                    .pImageInfo = &image_info,
                },
            };

            vkUpdateDescriptorSets(s->device, Array_Len(descriptor_writes), descriptor_writes, 0, NULL);
        }
    }

    VkFence fence = s->fences_frame_in_flight[s->frame_index];

    vkWaitForFences(s->device, 1, &fence, VK_TRUE, UINT64_MAX);
    vkResetFences(s->device, 1, &fence);

    u32 image_index;
    // TODO: Can this fail?
    VkSemaphore semaphore_image_available = s->semaphores_image_available[s->frame_index];

    vkAcquireNextImageKHR(s->device, s->swapchain, UINT64_MAX, semaphore_image_available, VK_NULL_HANDLE, &image_index);

    VkCommandBuffer command_buffer = s->command_buffers[s->frame_index];

    vkResetCommandBuffer(command_buffer, 0);

    VkCommandBufferBeginInfo cmd_begin_cinfo = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        /*.flags = 0, // Optional*/
        /*.pInheritanceInfo = NULL; // Optional*/
    };

    if(vkBeginCommandBuffer(command_buffer, &cmd_begin_cinfo) != VK_SUCCESS) {
        fmt_msg_puts("ERROR: Unable to begin Vulkan command buffer.\n");
        return;
    }

    // TODO: We only want to use a clear color if the render pass was created with
    // VK_ATTACHMENT_LOAD_OP_CLEAR.
    VkClearValue clear_values[] = {
        {
            .color = {{0.0f, 0.0f, 0.0f, 1.0f}},
        },

        {
            .depthStencil = {1.0f, 0}
        }
    };

    VkRenderPassBeginInfo render_pass_begin = {
        .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,
        .renderPass = s->render_pass,
        .framebuffer = s->framebuffers[image_index],

        .renderArea.offset = {0, 0},
        .renderArea.extent = s->swapchain_extent,

        .clearValueCount = Array_Len(clear_values),
        .pClearValues = clear_values,
    };
    // TODO: can this fail?
    vkCmdBeginRenderPass(command_buffer, &render_pass_begin, VK_SUBPASS_CONTENTS_INLINE);

    vkCmdBindPipeline(command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS, s->graphics_pipeline);

    VkViewport viewport = {
        .x = 0.0f,
        .y = 0.0f,
        .width = s->swapchain_extent.width,
        .height = s->swapchain_extent.height,
        .minDepth = 0,
        .maxDepth = 1
    };
    vkCmdSetViewport(command_buffer, 0, 1, &viewport);

    VkRect2D scissor = {
        .offset = {0, 0},
        .extent = s->swapchain_extent,
    };
    vkCmdSetScissor(command_buffer, 0, 1, &scissor);

    // Bind the vertex buffer
    VkBuffer vertex_buffers[] = {s->vertex_buffer.handle};
    VkDeviceSize offsets[] = {0};
    vkCmdBindVertexBuffers(command_buffer, 0, 1, vertex_buffers, offsets);
    vkCmdBindIndexBuffer(command_buffer, s->index_buffer.handle, 0, VK_INDEX_TYPE_UINT16);

    // Bind the desciptor sets. This includes the uniform buffer.
    vkCmdBindDescriptorSets(command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS, s->pipeline_layout,
        0, 1, &s->descriptor_sets[s->frame_index], 0, NULL
    );

    /*vkCmdDraw(command_buffer, vertex_count, 1, 0, 0);*/
    vkCmdDrawIndexed(command_buffer, index_count, 1, 0, 0, 0);

    /*vkCmdDraw(command_buffer, vertex_count, 1, 0, 0);*/

    vkCmdEndRenderPass(command_buffer);

    if(vkEndCommandBuffer(command_buffer) != VK_SUCCESS) {
        fmt_msg_puts("ERROR: Failed to end Vulkan command buffer.\n");
        return;
    }

    // Update shader uniforms
    memcpy(s->uniform_buffers[s->frame_index].mapped_ptr, constants, sizeof(Shader_Constants));

    // NOTE: We're using VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT here in order to avoid
    // explicitly handling subpass dependencies.
    VkSemaphore wait_semaphores[] = {semaphore_image_available};
    VkPipelineStageFlags wait_stages[] = {VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT};
    VkSemaphore signal_semaphores[] = {s->semaphores_render_done[image_index]};

    VkSubmitInfo submit_info = {
        .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
        .waitSemaphoreCount = Array_Len(wait_semaphores),
        .pWaitSemaphores = wait_semaphores,
        .pWaitDstStageMask = wait_stages,

        .commandBufferCount = 1,
        .pCommandBuffers = &command_buffer,
        .signalSemaphoreCount = 1,
        .pSignalSemaphores = signal_semaphores,
    };

    if(vkQueueSubmit(s->graphics_queue, 1, &submit_info, fence) != VK_SUCCESS){
        fmt_msg_puts("ERROR: Unable to sumbit Vulkan queue.\n");
        return;
    }

    VkSwapchainKHR swapchains[] = {s->swapchain};
    VkPresentInfoKHR present_info = {
        .sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR,
        .waitSemaphoreCount = 1,
        .pWaitSemaphores = signal_semaphores,

        .swapchainCount = Array_Len(swapchains),
        .pSwapchains = swapchains,
        .pImageIndices = &image_index,
    };

    vkQueuePresentKHR(s->graphics_queue, &present_info);
}

// TODO: Implement this.
Cbed_API void vulkan_handle_resize(u32 width, u32 height){
    Vulkan_State *s = &vulkan__state;

    if(s->swapchain_extent.width == width && s->swapchain_extent.height == height)
        return;

    assert(0);

    vkDeviceWaitIdle(s->device);
    /*vulkan__destroy_swapchain();*/
    /*vulkan_create_swapchain(width, height);*/
}

Cbed_API bool vulkan_load_texture(u32 *pixels, u32 width, u32 height, Vulkan_Image *image){
    Vulkan_State *s = &vulkan__state;

    u32 img_bytes = width*height*sizeof(u32);

    u32 format = Vulkan__Target_Surface_Format; // TODO: Why not use Vulkan__Target_Surface_Format?
    /*u32 format = VK_FORMAT_R8G8B8A8_SRGB; // TODO: Why not use Vulkan__Target_Surface_Format?*/

    Vulkan_Buffer staging;
    if(!vulkan__create_buffer(&staging, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
        img_bytes
    )){
        return false;
    }

    vulkan__map_buffer(&staging);
    memcpy(staging.mapped_ptr, pixels, img_bytes);
    vulkan__unmap_buffer(&staging);

    if(!vulkan__create_image(width, height, format, VK_IMAGE_TILING_OPTIMAL,
    VK_IMAGE_USAGE_TRANSFER_DST_BIT|VK_IMAGE_USAGE_SAMPLED_BIT, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
    image)){
        vulkan__destroy_buffer(&staging);
        return false;
    }

    transition_image_layout(image->image, VK_FORMAT_R8G8B8A8_SRGB, VK_IMAGE_LAYOUT_UNDEFINED,
        VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL
    );

    vulkan__copy_buffer_to_image(staging.handle, image->image, width, height);
    transition_image_layout(image->image, format,
        VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
    );

    image->view = vulkan__create_image_view(
        image->image, Vulkan__Target_Surface_Format, VK_IMAGE_ASPECT_COLOR_BIT
    );
    if(!image->view){
        vulkan__destroy_buffer(&staging);
        return false;
    }

    // TODO: Is it safe to destroy the buffer now? How do we know when the image transfer is
    // done?
    vulkan__destroy_buffer(&staging);
    return true;
}

Cbed_API void vulkan_unload_image(Vulkan_Image *image){
    Vulkan_State *s = &vulkan__state;

    if(image->view){
        vkDestroyImageView(s->device, image->view, NULL);
        image->view = NULL;
    }

    if(image->image){
        vkDestroyImage(s->device, image->image, NULL);
        image->image = NULL;
    }

    if(image->memory){
        vkFreeMemory(s->device, image->memory, NULL);
        image->memory = NULL;
    }
}

Cbed_API void vulkan_destroy(){
    Vulkan_State *s = &vulkan__state;

    // Wait until all pending operations are completed before freeing resources.
    vkDeviceWaitIdle(s->device); // TODO: This can fail, but why check it?

    vkDestroySampler(s->device, s->texture_sampler, NULL);

    vulkan__destroy_buffer(&s->vertex_buffer);
    vulkan__destroy_buffer(&s->index_buffer);

    //
    // TODO: Are all of these null if invalid/not created?
    //
    for_count(u32, i, Vulkan__Frames_In_Flight){
        vkDestroySemaphore(s->device, s->semaphores_image_available[i], NULL);
        vkDestroyFence(s->device, s->fences_frame_in_flight[i], NULL);
    }

    for_count(u32, i, s->swapchain_images_count){
        vkDestroySemaphore(s->device, s->semaphores_render_done[i], NULL);
    }
    free(s->semaphores_render_done);
    s->semaphores_render_done = NULL;

    if(s->framebuffers){
        for_count(u32, i, s->swapchain_images_count){
            vkDestroyFramebuffer(s->device, s->framebuffers[i], NULL);
        }
        free(s->framebuffers);
        s->framebuffers = NULL;
    }

    if(s->render_pass) vkDestroyRenderPass(s->device, s->render_pass, nullptr);

    vulkan_unload_image(&s->depth_image);

    if(s->command_pool){
        vkDestroyCommandPool(s->device, s->command_pool, NULL);
    }

    if(s->graphics_pipeline){
        vkDestroyPipeline(s->device, s->graphics_pipeline, NULL);
    }

    if(s->pipeline_layout){
        vkDestroyPipelineLayout(s->device, s->pipeline_layout, NULL);
    }

    vulkan__destroy_swapchain();

    for_count(u32, i, Array_Len(s->uniform_buffers)){
        vulkan__destroy_buffer(&s->uniform_buffers[i]);
    }

    vkDestroyDescriptorPool(s->device, s->descriptor_pool, NULL);
    vkDestroyDescriptorSetLayout(s->device, s->descriptor_set_layout, NULL);

    if(s->device){
        vkDestroyDevice(s->device, NULL);
    }

    if(s->surface){
        vkDestroySurfaceKHR(s->instance, s->surface, NULL);
    }

    if(s->instance){
        vkDestroyInstance(s->instance, NULL);
    }
}

Cbed_API void vulkan_wait_until_idle(){
    Vulkan_State *s = &vulkan__state;
    vkDeviceWaitIdle(s->device); // TODO: This can fail, but why check it?
}
