//------------------------------------------------------------------------------
// Authors:   tspike (github.com/tspike2k)
// Copyright: Copyright (c) 2025
// License:   Boost Software License 1.0 (https://www.boost.org/LICENSE_1_0.txt)
//------------------------------------------------------------------------------

#ifndef CBED_DRAW_H
#define CBED_DRAW_H

// TODO: Get drawing to work with software rendering.

// TODO: Rather than giving each layer a fixed-size buffer, perhaps we should go back to
// a linked-list approach. Calls to draw_text would allocate a command and a quad for every
// character in the string. This would complicate the internals, but simplify the API.
// Perhaps it's worth it?

#include "common.h"
#include "math.h"
#include "font.h"

// User configures the values between Draw_Layer_None and Draw_Layer_Total
enum{
    Draw_Layer_None,
    Draw_Layer_World,
    Draw_Layer_HUD,
    Draw_Layer_Total,
};

typedef size_t Draw_Texture;
typedef size_t Draw_Shader;

// Combining forward and inverse matrices into one struct thanks to Handmade Hero
typedef struct{
    Mat4 mat;
    Mat4 inv;
} Draw_XForm;

typedef struct {
    Draw_XForm proj;
    Draw_XForm view;
    Vec3       center;
    Vec3       facing;
} Camera;

typedef struct {
    Vec3 pos;
    Vec3 normal;
    Vec2 uv;
    u32 color;
} Draw_Vertex;

Cbed_API Camera *draw_get_default_camera();
Cbed_API void draw_set_camera(Camera* camera);
Cbed_API Vec2 camera_project(Camera* camera, Vec3 world_p, float screen_w, float screen_h);
Cbed_API Vec3 camera_unproject(Camera* camera, Vec2 screen_p, float screen_w, float screen_h);

// TODO: Put these into math.c
Cbed_API Mat4 invert_view_matrix(Mat4 view);
Cbed_API Mat4 make_lookat_matrix(Vec3 camera_pos, Vec3 look_pos, Vec3 up_pos);
Cbed_API Draw_XForm orthographic_projection(Rect bounds, float n, float f);
Cbed_API Draw_XForm camera_view_from_polar(Vec3 camera_polar, Vec3 camera_target, Vec3 up);

Cbed_API bool draw_begin(Buffer *memory);
Cbed_API void draw_end();
Cbed_API void draw_frame_begin();
Cbed_API void draw_frame_end();
Cbed_API u32  draw_set_layer(u32 layer_index);

Cbed_API void draw_rect(Rect r, u32 color);
Cbed_API void draw_rect_textured(Rect r, uint32_t color, Draw_Texture texture, Rect uvs);
Cbed_API void draw_rect_outline(Rect r, u32 color, float border);
Cbed_API void draw_vertices(Mat4 xform, Draw_Vertex *v, size_t vertex_count);
Cbed_API void draw_2d_line(Vec2 p0, Vec2 p1, u32 color, f32 thickness);
Cbed_API void draw_circle(Vec2 center, float radius, u32 color);

// Default shaders
Cbed_API void draw_set_shader_3D();
Cbed_API void draw_set_shader_2D();

Cbed_API Draw_Texture draw_create_texture(u32 width, u32 height, u32 *pixels, u32 flags);
Cbed_API void draw_destroy_texture(Draw_Texture *texture);

//
// Fonts
//

typedef enum{
    Font_Align_Left,
    Font_Align_Center,
    Font_Align_Right,
} Font_Align;

Cbed_API Font *draw_load_font(const char* font_name, void *memory, size_t memory_size);
Cbed_API void draw_text(Vec2 baseline, u32 color, Font *font, const char* text, size_t text_len);
Cbed_API Vec2 font_align_text(Font *font, Font_Align font_align, const char *text, size_t text_len, Rect bounds);

#endif // CBED_DRAW_H
