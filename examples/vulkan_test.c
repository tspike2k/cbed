//------------------------------------------------------------------------------
// Authors:   tspike (github.com/tspike2k)
// Copyright: Copyright (c) 2026
// License:   Boost Software License 1.0 (https://www.boost.org/LICENSE_1_0.txt)
//------------------------------------------------------------------------------

// To build, use the following:
// gcc -g examples/vulkan_test.c -I src -lvulkan -lX11

/*
    IMPORTANT: If enabling debugging for Vulkan, make sure the validation layers are installed!
    This can be done in arch using the following command:
        sudo pacman -S vulkan-validation-layers
*/

#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/extensions/XInput2.h>
#include <stdlib.h> // free
#include "cbed/common.c"
#define Display_Vulkan
#include "cbed/display.c"
#include "cbed/vulkan.h"
#include "cbed/files.c"
#include "cbed/obj.c"
#include "cbed/img.c"
#include "cbed/os.c"
#include "cbed/math.c"

u8 g_scratch[8*1024*1024];
u8 g_temp[8*1024*1024];
u8 g_memory[4*1024*1024];

/*#define Window_W 512*/
/*#define Window_H 512*/

#define Window_W 800
#define Window_H 600


Cbed_API Mat4 mat4_perspective(f32 fov, float aspect_ratio, float n, float f){
#if 0
    // NOTE: This one works pretty well for OpenGL. However, it doesn't work for Vulkan.
    f32 e = tan(fov*0.5f);

    f32 a = 1.0f / (aspect_ratio*e);
    f32 b = 1.0f / e;
    f32 c = (f+n) / (n-f);
    f32 d = (2.0f*f*n)/(n-f);

    Mat4 result = {{
        {a, 0,  0, 0},
        {0, b,  0, 0},
        {0, 0,  c, -1},
        {0, 0, d, 0},
    }};
#else
    f32 e = tan(fov*0.5f);

    // NOTE: For 'b', we divide by -1 in order to account for Vulkan's use of Y+ is down
    // clip space (is that correct?). You're supposed to also be able to use a negative viewport
    // height so that Vulkan will flip the Y for you, but this doesn't seem to work at all,
    // even though it's supposed to be supported since 1.1. This does mean we will need to use
    // a different winding order, but that's probably fine.
    f32 a = 1.0f / (e * aspect_ratio);
    f32 b = -(1.0f / e);
    f32 c = f / (f-n);
    f32 d = (f*n)/(n-f);

    Mat4 result = {{
        {a, 0, 0, 0},
        {0, b, 0, 0},
        {0, 0, c, d},
        {0, 0, 1, 0},
    }};

#endif

    /*
    TODO: Combining the forward and inverse projection matrices should result in the
    Identity matrix. mat4_mul(result.mat, result.inv) produces the following:
    {1, 0,          0, 0},
    {0, 1,          0, 0},
    {0, 0, 0.99999994, 0},
    {0, 0,          0, 1}

    This is very close. It's likely a floating-point precision issue. However, we should
    give this a closer look.
    */

    return result;
}

static Mat4 mat4_orthographic(Rect bounds, float near, float far){
    // Orthographic adapted from here:
    // https://songho.ca/opengl/gl_projectionmatrix.html#ortho
    // https://en.wikipedia.org/wiki/Orthographic_projection
    f32 left   = - bounds.extents.x;
    f32 right  = + bounds.extents.x;
    f32 top    = - bounds.extents.y;
    f32 bottom = + bounds.extents.y;

    f32 a = 2.0f / (right - left);
    f32 b = (2.0f / (top - bottom));
    f32 c = -(1.0f / (near - far));
    f32 x = -((right + left) / (right - left));
    f32 y = -((top + bottom) / (top - bottom));
    f32 z = -(near / (near - far));

    Mat4 result = {{
        {a, 0, 0, x},
        {0, b, 0, y},
        {0, 0, c, z},
        {0, 0, 0, 1},
    }};
    return result;
}

// NOTES: Vulkan uses a right-handed coordinate system.
//
// Sources:
// https://johannesugb.github.io/gpu-programming/setting-up-a-proper-vulkan-projection-matrix/

static bool texture_from_file(Vulkan_Image *image, const char *file_name, Buffer *temp, Buffer *scratch){
    bool succeeded = false;

    Buffer temp_restore = *temp;
    Buffer scratch_restore = *scratch;

    Img_Pixels pixels = img_load_tga(file_name, temp, scratch);
    if(pixels.data && vulkan_load_texture(pixels.data, pixels.width, pixels.height, image)){
        succeeded = true;
    }

    *temp = temp_restore;
    *scratch = scratch_restore;

    return succeeded;
}

typedef struct{
    u32     vertex_count;
    Vertex *vertex;
    u32     index_count;
    u16    *index;
} Mesh;

static bool load_mesh(Mesh *mesh, const char *file_name, Buffer *memory, Buffer *scratch){
    bool result = false;

    // TODO: This is a hack. We only convert the first group in the OBJ file.
    Obj_Parsed obj;
    if(obj_parse_file(&obj, file_name, scratch)){
        obj_iterate_groups(group, obj){
            Obj_Mesh gm = obj_convert_group(&obj, group, memory, scratch);
            mesh->index = gm.index;
            mesh->index_count = gm.index_count;

            mesh->vertex = buffer_push_array(Vertex, memory, gm.vertex_count);
            for_count(u32, i, gm.vertex_count){
                Obj_Vertex src = obj_convert_face_vertex(&obj, gm.vertex[i]);
                Vertex   *dest = &mesh->vertex[i];

                dest->pos   = v2(src.position.x, src.position.y);
                dest->color = src.color;
            }

            result = true;
            break;
        }
    }

    return result;
}

int main(void){
    Buffer memory  = {g_memory, Array_Len(g_memory)};
    Buffer temp    = {g_temp, Array_Len(g_temp)};
    Buffer scratch = {g_scratch, Array_Len(g_scratch)};

    bool running = display_begin("Vulkan Test", 1024, 768, Display_Flag_Hardware_Render);

    Vulkan_Image texture = {0};
    if(!texture_from_file(&texture, "./bin/benrath.tga", &temp, &scratch)){
        running = false;
    }

    Mesh mesh = {0};
    if(!load_mesh(&mesh, "./bin/cube.obj", &memory, &scratch)){
        running = false;
    }


#if 0
    u32     mesh_vertices_count = 0;
    Vertex *mesh_vertices = NULL;
    u16    *mesh_indeces  = NULL;

    Obj_Data obj_data;
    if(obj_parse_file(&obj_data, "./bin/cube.obj", &temp, &scratch)){
        u32 vertices_per_face = 3;
        mesh_vertices_count = obj_data.faces_count * vertices_per_face;
        mesh_vertices = buffer_push_array(Vertex, &memory, mesh_vertices_count);

        // TODO: Are these the correct indeces for an obj file? I think so.
        mesh_indeces = buffer_push_array(u16, &memory, mesh_vertices_count);
        for_count(u32, i, mesh_vertices_count){
            mesh_indeces[i] = i;
        }

        for_count(u32, face_index, obj_data.faces_count){
            Obj_Polygon polygon = obj_polygon_from_face(&obj_data, face_index);

            assert(polygon.flags & (Obj_Flag_Texture | Obj_Flag_Normal));
            assert(polygon.vertex_count == vertices_per_face);

            for_count(u32, v_index, vertices_per_face){
                Obj_Vertex *src = &polygon.vertex[v_index];
                Vertex *dest = &mesh_vertices[face_index * vertices_per_face + v_index];

                dest->pos    = v3(src->position.x, src->position.y, src->position.z);
                dest->normal = src->normal;
                dest->uv     = v2(src->texture.x, src->texture.y);
            }
        }
    }
    else{
        fmt_msg_puts("ERROR: Unable to load obj file.\n");
        running = false;

    };

    u32 mesh_vertex_buffer_size = sizeof(Vertex) * mesh_vertices_count;
    u32 mesh_index_buffer_size  = sizeof(u16) * mesh_vertices_count;
    u32 mesh_buffer_size = mesh_vertex_buffer_size + mesh_index_buffer_size;

    VkBufferUsageFlags mesh_usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT;
#endif

#if 0
    // TODO: Should we call this vulkan_create_mapped_buffer?
    Vulkan_Buffer mesh_buffer;
    if(running && vulkan_create_buffer(mesh_buffer_size, mesh_usage, &mesh_buffer)){
        memcpy(mesh_buffer.mapped_ptr, mesh_vertices, mesh_vertex_buffer_size);
        void *index_buffer_memory = mesh_buffer.mapped_ptr + mesh_vertex_buffer_size;
        memcpy(index_buffer_memory, mesh_indeces, mesh_index_buffer_size);
    }
    else{
        running = false;
    }

    Vulkan_Image texture;
    if(running){
        Img_Pixels pixels = img_load_tga("./bin/test.tga", &temp, &scratch);
        if(pixels.data){
            if(!vulkan_load_texture(pixels.data, pixels.width, pixels.height, &texture)){
                running = false;
            }
        }
        else{
            running = false;
        }
    }
#endif

    Shader_Constants constants = {
        .mat_model = Mat4_Identity,
        .mat_view  = Mat4_Identity,
        .mat_proj  = Mat4_Identity,
    };



    u64 timestamp_prev = os_timestamp_ns();

    f32 t = 0;

    // What we want to do is to use a right-handed coordinate system where +x point forward,
    // -y points left, and +z points upwards.
    Vec3 up_vector = v3(0, 0, 1);

    Vec3 camera_polar = v3(90, -45, 1);
    int camera_zoom_dir = 0;

    while(running){
        u64 timestamp_current = os_timestamp_ns();
        f32 dt = ns_to_sec(timestamp_current - timestamp_prev);
        timestamp_prev = timestamp_current;

        Event event;
        while(display_next_event(&event)){
            switch(event.type){
                default: break;

                case Event_Type_Window_Close:{
                    running = false;
                } break;

                case Event_Type_Key:{
                    Event_Key *key = &event.key;
                    if(!key->is_repeat){
                        switch(key->id){
                            default: break;

                            case Key_ID_Escape:{
                                running = false;
                            } break;

                            case Key_ID_Arrow_Up:{
                                if(key->pressed)
                                    camera_zoom_dir = 1;
                                else
                                    camera_zoom_dir = 0;
                            } break;

                            case Key_ID_Arrow_Down:{
                                if(key->pressed)
                                    camera_zoom_dir = -1;
                                else
                                    camera_zoom_dir = 0;
                            } break;
                        }
                    }
                } break;

                case Event_Type_Mouse_Motion:{
                    Event_Mouse_Motion *motion = &event.mouse_motion;

                    float cam_speed = 4.0f * dt;
                    Vec3 delta = v3(motion->rel_x * cam_speed, motion->rel_y*cam_speed, 0);
                    camera_polar = v3_add(camera_polar, delta);
                    camera_polar.y = CLAMP(camera_polar.y, -78.75f, 0.0f);
                } break;
            }
        }

        if(camera_zoom_dir != 0){
            camera_polar.z += ((f32)camera_zoom_dir)*dt;
            printf("z: %f\n", camera_polar.z);
        }

        /*Rect ortho_bounds = rect_from_min_wh(v2(0, 0), 0.5f + camera_polar.z, 0.5f + camera_polar.z);*/
        Rect ortho_bounds = {v2(0, 0), v2(0.5f + camera_polar.z, 0.5f + camera_polar.z)};

        Vec3 camera_target = v3(0, 0, 0);
        /*Vec3 camera_world = polar_to_world(camera_polar, camera_target);*/
        Vec3 camera_world = v3(2, 2, 2);

        t += dt;
        f32 aspect_ratio = ((f32)Window_W) / ((f32)Window_H);

        Mat4 x_form = mat4_rot_z(t*deg_to_rad(90));

        constants.mat_model = x_form;
        constants.mat_view  = mat4_lookat(camera_world, camera_target, up_vector);
        /*constants.mat_proj  = mat4_orthographic(ortho_bounds, 0.1f, 10.0f);*/
        constants.mat_proj  = mat4_perspective(deg_to_rad(45), aspect_ratio, 0.1f, 10.0f);

        // NOTE: Vulkan uses column-major matrices while our math library uses row-major.
        // We can make it compatible with Vulkan by transposing each matrix.
        constants.mat_model = mat4_transpose(constants.mat_model);
        constants.mat_view  = mat4_transpose(constants.mat_view);
        constants.mat_proj  = mat4_transpose(constants.mat_proj);

        vulkan_draw_test_triangle(&constants);
        display_flip_backbuffer();
        display_end_frame();
    }

    vulkan_unload_image(&texture);

    display_end();
    return 0;
}
