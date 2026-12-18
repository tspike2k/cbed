//------------------------------------------------------------------------------
// Authors:   tspike (github.com/tspike2k)
// Copyright: Copyright (c) 2026
// License:   Boost Software License 1.0 (https://www.boost.org/LICENSE_1_0.txt)
//------------------------------------------------------------------------------
#ifndef CBED_VULKAN
#define CBED_VULKAN

#include <vulkan/vulkan.h>
#include "common.h"
#include "math.h"

#ifdef OS_Linux
#  include <X11/Xlib.h>
#endif

typedef struct{
    Vec3 pos;
    Vec3 color;
    Vec2 texture;
} Vertex;

typedef struct{
    Mat4 mat_model;
    Mat4 mat_view;
    Mat4 mat_proj;
} Shader_Constants;

typedef struct{
    VkImage        image; // TODO: Call this handle?
    VkDeviceMemory memory;
    VkImageView    view;
} Vulkan_Image;

typedef struct{
    VkBuffer       handle;
    VkDeviceMemory memory;
    void          *mapped_ptr;
} Vulkan_Buffer;

typedef struct{
    const char* app_name;
    u32 window_width;
    u32 window_height;
    bool debug_mode;
    Buffer *memory;

#ifdef OS_Linux
    Display *xlib_display;
    Window   xlib_window;
#endif
} Vulkan_Init_Params;

// TODO: We should have a "vulkan_handle_resize() function that will re-create the swapchain
// when a resize event is generated.

Cbed_API bool vulkan_init(Vulkan_Init_Params *params);
Cbed_API void vulkan_destroy();
Cbed_API void vulkan_handle_resize(u32 width, u32 height);
Cbed_API bool vulkan_load_texture(u32 *pixels, u32 width, u32 height, Vulkan_Image *image);
Cbed_API void vulkan_unload_image(Vulkan_Image *image);
Cbed_API void vulkan_draw_test_mesh(Shader_Constants *constants, Vertex *vertex, u32 vertex_count, u16 *index, u32 index_count, Vulkan_Image texture);
Cbed_API void vulkan_wait_until_idle();


/*
Cbed_API bool vulkan_create_buffer(u32 size, VkBufferUsageFlags usage, Vulkan_Buffer *buffer);
Cbed_API bool vulkan_load_texture(u32 *pixels, u32 width, u32 height, Vulkan_Image *texture);
*/

#endif // CBED_VULKAN
