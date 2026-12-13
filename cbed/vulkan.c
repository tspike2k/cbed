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
    - Fix synchronization bugs.
    - Greatly improve our cleanup code. Figure out how best to handle cleanup of resources
    on early exit. Or maybe do away with early exit entirely? We could do the old C way of
    "goto" an error label. If only C had defer, this would actually be quite easy.
    - Follow the "Swap chain recreation" section.
    - Follow the "Staging buffer" chapter.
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
    VkCommandBuffer command_buffers[Vulkan__Frames_In_Flight];
    VkSemaphore     semaphores_image_available[Vulkan__Frames_In_Flight];
    VkSemaphore    *semaphores_render_done; // This is the length of swapchain_images_count
    VkFence         fences_frame_in_flight[Vulkan__Frames_In_Flight];
    Vulkan_Buffer   uniform_buffers[Vulkan__Frames_In_Flight];

    Vulkan_Buffer   vertex_buffer;
    Vulkan_Buffer   index_buffer;

    u32 frame_index;

    VkSwapchainKHR swapchain;
    VkExtent2D     swapchain_extent;
    u32            swapchain_images_count;
    VkImage       *swapchain_images;
    VkImageView   *swapchain_image_views; // Length of swapchain_images_count
    VkFramebuffer *framebuffers;          // Length of swapchain_images_count

    Vulkan_Init_Params init_params; // Client data.
} Vulkan_State;

static Vulkan_State vulkan__state;

static Vertex vulkan__test_vertices[] = {
    {v2(-0.5f, -0.5f), v3(1.0f, 0.0f, 0.0f)},
    {v2(0.5f, -0.5f), v3(0.0f, 1.0f, 0.0f)},
    {v2(0.5f, 0.5f), v3(0.0f, 0.0f, 1.0f)},
    {v2(-0.5f, 0.5f), v3(1.0f, 1.0f, 1.0f)}
};

static u16 vulkan__test_indeces[] = {
    0, 1, 2, 2, 3, 0
};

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

        if(props->properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU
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
                      && features_1_2.timelineSemaphore;

#else
    bool supports_features = true;
#endif

    bool result = is_valid_device && supports_features;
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
        VkImageViewCreateInfo view_cinfo = {
            .sType    = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
            .image    = s->swapchain_images[i],
            .viewType = VK_IMAGE_VIEW_TYPE_2D,
            .format   = Vulkan__Target_Surface_Format,
            /*.components.r = VK_COMPONENT_SWIZZLE_IDENTITY,*/
            /*.components.g = VK_COMPONENT_SWIZZLE_IDENTITY,*/
            /*.components.b = VK_COMPONENT_SWIZZLE_IDENTITY,*/
            /*.components.a = VK_COMPONENT_SWIZZLE_IDENTITY,*/
            .subresourceRange = {
                .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                .levelCount = 1,
                .layerCount = 1,
            },
        };

        if(vkCreateImageView(s->device, &view_cinfo, NULL, &s->swapchain_image_views[i]) != VK_SUCCESS){
            fmt_msg_puts("ERROR: Unable to create Vulkan swapchain image view.\n");
            return false;
        }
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
    VkPhysicalDeviceFeatures device_features = {};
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
        /*.pEnabledFeatures = &device_features,*/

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

    VkDescriptorSetLayoutBinding ubo_layout_binding = {
        .binding = 0,
        .descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
        .descriptorCount = 1,
        .stageFlags = VK_SHADER_STAGE_VERTEX_BIT,
    };

    VkDescriptorSetLayoutCreateInfo layout_cinfo = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .bindingCount = 1,
        .pBindings = &ubo_layout_binding,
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
    VkVertexInputAttributeDescription attribute_desc[2] = {
        {
            .binding  = 0,
            .location = 0,
            .format = Vulkan__Format_Vec2,
            .offset = Offset_Of(Vertex, pos),
        },
        {
            .binding  = 0,
            .location = 1,
            .format = Vulkan__Format_Vec3,
            .offset = Offset_Of(Vertex, color),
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
        /*.cullMode = VK_CULL_MODE_BACK_BIT,*/
        /*.frontFace = VK_FRONT_FACE_CLOCKWISE,*/
        /*.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE,*/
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
    // Render pass setup
    //

    // NOTE: If we don't want to clear the surface first, use VK_ATTACHMENT_LOAD_OP_LOAD.
    VkAttachmentLoadOp load_op = VK_ATTACHMENT_LOAD_OP_CLEAR;

    VkAttachmentDescription color_attachment = {
        .format = Vulkan__Target_Surface_Format,
        .samples = VK_SAMPLE_COUNT_1_BIT,
        .loadOp = load_op,
        .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
        .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
        .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
        .finalLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
    };

    // Create subpasses.
    VkAttachmentReference color_attachment_ref = {
        .attachment = 0,
        .layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
    };

    VkSubpassDescription subpass = {
        .pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS,
        .colorAttachmentCount = 1,
        .pColorAttachments = &color_attachment_ref,
    };

    VkRenderPassCreateInfo render_pass_cinfo = {
        .sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO,
        .attachmentCount = 1,
        .pAttachments = &color_attachment,
        .subpassCount = 1,
        .pSubpasses = &subpass,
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
        /*.pDepthStencilState = &depthStencilState,*/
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
    // Create the framebuffers
    //

    s->framebuffers = malloc(sizeof(VkFramebuffer) * s->swapchain_images_count);

    for_count(u32, i, s->swapchain_images_count){
        // For now, this is only the color attachment.
        VkImageView attachments[] = {
            s->swapchain_image_views[i],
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
    // Create vertex/index buffers
    //

    u32 target_buffer_size = sizeof(Vertex) * Array_Len(vulkan__test_vertices);

    // NOTE: The use of VK_MEMORY_PROPERTY_HOST_COHERENT_BIT tells Vulkan to bypass things like
    // caching and apply writes to the memory as soon as possible. This can also be done
    // using vkFlushMappedMemoryRanges, which may have better performance.
    if(!vulkan__create_buffer(&s->vertex_buffer, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
        target_buffer_size
    )){
        return false;
    }

    // Fill the vertex buffer with data
    vulkan__map_buffer(&s->vertex_buffer);
    memcpy(s->vertex_buffer.mapped_ptr, vulkan__test_vertices, target_buffer_size);
    vulkan__unmap_buffer(&s->vertex_buffer);

    u32 index_buffer_size = Array_Len(vulkan__test_indeces) * sizeof(s16);
    if(!vulkan__create_buffer(&s->index_buffer, VK_BUFFER_USAGE_INDEX_BUFFER_BIT,
        VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT | VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT,
        target_buffer_size
    )){
        return false;
    }

    vulkan__map_buffer(&s->index_buffer);
    memcpy(s->index_buffer.mapped_ptr, vulkan__test_indeces, index_buffer_size);
    vulkan__unmap_buffer(&s->index_buffer);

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

    VkDescriptorPoolSize desc_pool_size = {
        .type = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
        .descriptorCount = Vulkan__Frames_In_Flight,
    };

    VkDescriptorPoolCreateInfo desc_pool_cinfo = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
        .poolSizeCount = 1,
        .pPoolSizes = &desc_pool_size,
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

    return true;
}

Cbed_API void vulkan_draw_test_triangle(Shader_Constants *constants){
    Vulkan_State *s = &vulkan__state;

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
    VkClearValue clear_color = {{{0.0f, 0.0f, 0.0f, 1.0f}}};

    VkRenderPassBeginInfo render_pass_begin = {
        .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,
        .renderPass = s->render_pass,
        .framebuffer = s->framebuffers[image_index],

        .renderArea.offset = {0, 0},
        .renderArea.extent = s->swapchain_extent,

        .clearValueCount = 1,
        .pClearValues = &clear_color,
    };
    // TODO: can this fail?
    vkCmdBeginRenderPass(command_buffer, &render_pass_begin, VK_SUBPASS_CONTENTS_INLINE);

    vkCmdBindPipeline(command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS, s->graphics_pipeline);

    VkViewport viewport = {
        .x = 0.0f,
        .y = 0.0f,
        .width = s->swapchain_extent.width,
        .height = s->swapchain_extent.height,
        .minDepth = 0.0f,
        .maxDepth = 1.0f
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

    u32 vertex_count = Array_Len(vulkan__test_vertices);
    /*vkCmdDraw(command_buffer, vertex_count, 1, 0, 0);*/
    vkCmdDrawIndexed(command_buffer, Array_Len(vulkan__test_indeces), 1, 0, 0, 0);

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


#if 0
Cbed_API void vulkan_draw_test_triangle(){
    Vulkan_State *s = &vulkan__state;

    // TODO: This is the only reason we're not getting spammed with sync errors. Figure out why.
    /*vkDeviceWaitIdle(s->device);*/

    // Wait for any frames in flight to complete.
    vkWaitForFences(s->device, 1, &s->fences_frame_in_flight[s->frame_index], VK_TRUE, UINT64_MAX);
    vkResetFences(s->device, 1, &s->fences_frame_in_flight[s->frame_index]); // Reset the fence once we're done waiting

    // TODO: Can this fail?
    u32 swapchain_image_index = 0;
    // TODO: This can return VK_ERROR_OUT_OF_DATE_KHR, which requires the swapchain be rebuilt.
    // It's not something that should result in aborting the application.
    vkAcquireNextImageKHR(s->device, s->swapchain, UINT64_MAX, s->semaphore_image_available[s->frame_index], VK_NULL_HANDLE, &swapchain_image_index);

    u32 window_w = s->init_params.window_width;
    u32 window_h = s->init_params.window_height;

    VkClearValue clear_value = {
        .color = {{0.0f, 0.0f, 0.2f, 1.0f}}
    };

    VkRenderingAttachmentInfo color_attachment_info = {
        .sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
        .imageView = s->swapchain_image_views[swapchain_image_index],
        .imageLayout = VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL,
        .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
        .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
        .clearValue = clear_value
    };

#if 0
    VkRenderingAttachmentInfo depth_attachment_info = {
        .sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
        .imageView = depthImageView,
        .imageLayout = VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL,
        .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
        .storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
        .clearValue = {.depthStencil = {1.0f,  0}}
    };
#endif

    VkRenderingInfo rendering_info = {
        .sType = VK_STRUCTURE_TYPE_RENDERING_INFO,
        .renderArea = {
            .extent = {.width = window_w, .height = window_h } // TODO: Why not swapchain extents?
        },
        .layerCount = 1,
        .colorAttachmentCount = 1,
        .pColorAttachments = &color_attachment_info,
        /*.pDepthAttachment = &depthAttachmentInfo*/
    };

    VkCommandBuffer command_buffer = s->command_buffer;
    vkResetCommandBuffer(command_buffer, 0); // TODO: Can this fail?

    VkCommandBufferBeginInfo cmd_begin_cinfo = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        /*.flags = 0, // Optional*/
        /*.pInheritanceInfo = NULL; // Optional*/
    };

    if(vkBeginCommandBuffer(command_buffer, &cmd_begin_cinfo) != VK_SUCCESS) {
        fmt_msg_puts("ERROR: Unable to begin Vulkan command buffer.\n");
        return;
    }

    // We need to be able to "transition image layouts" for a given swapchain images's
    // color and depth buffers.
    // TODO: What does "transition image layouts" even mean?
    VkImageMemoryBarrier2 outputBarriers[] = {
        {
            .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
            .srcStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
            .srcAccessMask = 0,
            .dstStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
            .dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
            .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED,
            .newLayout = VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL,
            .image = s->swapchain_images[swapchain_image_index],
            .subresourceRange = {.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT, .levelCount = 1, .layerCount = 1 }
        },
#if 0
        {
            .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
            .srcStageMask = VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
            .srcAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
            .dstStageMask = VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT,
            .dstAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
            .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED,
            .newLayout = VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL,
            .image = depthImage,
            .subresourceRange = {.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT, .levelCount = 1, .layerCount = 1 }
        }
#endif
    };

    VkDependencyInfo barrierDependencyInfo = {
        .sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
        .imageMemoryBarrierCount = Array_Len(outputBarriers),
        .pImageMemoryBarriers = outputBarriers
    };
    vkCmdPipelineBarrier2(command_buffer, &barrierDependencyInfo); // TODO: Can this fail?


    vkCmdBeginRendering(command_buffer, &rendering_info); // TODO: Can this fail?

    vkCmdBindPipeline(command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS, s->graphics_pipeline);

    VkViewport viewport = {
        .x = 0.0f,
        .y = 0.0f,
        .width = s->swapchain_extent.width,
        .height = s->swapchain_extent.height,
        .minDepth = 0.0f,
        .maxDepth = 1.0f
    };
    vkCmdSetViewport(command_buffer, 0, 1, &viewport);

    VkRect2D scissor = {
        .offset = {0, 0},
        .extent = s->swapchain_extent,
    };
    vkCmdSetScissor(command_buffer, 0, 1, &scissor);
    vkCmdDraw(command_buffer, 3, 1, 0, 0);

    vkCmdEndRendering(command_buffer); // TODO: Can this fail?

    VkImageMemoryBarrier2 barrierPresent = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
        .srcStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
        .srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
        .dstStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
        .dstAccessMask = 0,
        .oldLayout = VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL,
        .newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
        .image = s->swapchain_images[swapchain_image_index],
        .subresourceRange = {.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT, .levelCount = 1, .layerCount = 1 }
    };
    VkDependencyInfo barrierPresentDependencyInfo = {
        .sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
        .imageMemoryBarrierCount = 1,
        .pImageMemoryBarriers = &barrierPresent
    };
    vkCmdPipelineBarrier2(command_buffer, &barrierPresentDependencyInfo); // TODO: Can this fail?

    if(vkEndCommandBuffer(command_buffer) != VK_SUCCESS){
        fmt_msg_puts("ERROR: Unable to end Vulkan command buffer.\n");
        return;
    }

    VkSemaphoreSubmitInfo waitSemaphoreInfo = {
        .sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO,
        .semaphore = s->semaphore_image_available[s->frame_index],
        .stageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
    };
    VkCommandBufferSubmitInfo commandBufferSubmitInfo = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO,
        .commandBuffer = command_buffer
    };
    VkSemaphoreSubmitInfo signalSemaphoreInfo = {
        .sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO,
        .semaphore = s->semaphores_render_done[swapchain_image_index],
        .stageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
    };
    VkSubmitInfo2 submitInfo = {
        .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2,
        .waitSemaphoreInfoCount = 1,
        .pWaitSemaphoreInfos = &waitSemaphoreInfo,
        .commandBufferInfoCount = 1,
        .pCommandBufferInfos = &commandBufferSubmitInfo,
        .signalSemaphoreInfoCount = 1,
        .pSignalSemaphoreInfos = &signalSemaphoreInfo,
    };
    if(vkQueueSubmit2(s->graphics_queue, 1, &submitInfo, s->fences_frame_in_flight[s->frame_index]) != VK_SUCCESS){
        fmt_msg_puts("Unable to submit Vulkan queue.\n");
        return;
    }

    s->frame_index = (s->frame_index + 1) % Vulkan__Frames_In_Flight;

#if 0
    VkSubmitInfo submit_info = {
        .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
        .waitSemaphoreCount = Array_Len(wait_semaphores),
        .pWaitSemaphores = wait_semaphores,
        .pWaitDstStageMask = wait_stages,

        .commandBufferCount = 1,
        .pCommandBuffers = &command_buffer,

        .signalSemaphoreCount = Array_Len(signal_semaphores),
        .pSignalSemaphores = signal_semaphores
    };

    if(vkQueueSubmit(s->graphics_queue, 1, &submit_info, s->fence_frame_in_flight) != VK_SUCCESS){
        fmt_msg_puts("ERROR: Unable to submit Vulkan draw command buffer.\n");
    }
#endif

    VkSwapchainKHR swapchains[] = {s->swapchain};
    VkPresentInfoKHR present_info = {
        .sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR,
        .waitSemaphoreCount = 1,
        .pWaitSemaphores = &s->semaphores_render_done[swapchain_image_index],

        .swapchainCount = Array_Len(swapchains),
        .pSwapchains   = swapchains,
        .pImageIndices = &swapchain_image_index
    };

    vkQueuePresentKHR(s->graphics_queue, &present_info); // TODO: Can this fail?

}
#endif

Cbed_API void vulkan_destroy(){
    Vulkan_State *s = &vulkan__state;

    // Wait until all pending operations are completed before freeing resources.
    vkDeviceWaitIdle(s->device); // TODO: This can fail, but why check it?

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
