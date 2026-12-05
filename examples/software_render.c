//------------------------------------------------------------------------------
// Authors:   tspike (github.com/tspike2k)
// Copyright: Copyright (c) 2025
// License:   Boost Software License 1.0 (https://www.boost.org/LICENSE_1_0.txt)
//------------------------------------------------------------------------------

/*
TODO: Fix blitting errors along dest border.
*/

#include "cbed/common.c"
#include "cbed/files.c"
#include "cbed/img.c"
#include "cbed/math.c"
#include "cbed/random.c"
#include "cbed/display.h"
#include "cbed/os.c"

#define Res_X 1280
#define Res_Y 720

/*#define Res_X 1024*/
/*#define Res_Y 576*/

// TODO: Doesn't
typedef struct{
    u32 *pixels;
    int  width;
    int  height;
    int  line_advance;
} Pixel_Buffer;

typedef struct{
    Vec2 pos;
    Vec2 vel;
    Vec2 extents;
    Vec2 dest;
    u32  color;
} Entity;

typedef struct{
    Entity entities[2048];
} World;

typedef struct{
    Pixel_Buffer color_buffer;
    f32 *depth;
} Blit_Target;

u8 g_memory[16*1024*1024];
u8 g_scratch[4*1024*1024];

static Vec2 random_map_pos(Xorshift32 *rng){
    Vec2 p = {
        random_f32_between(xs32_rand(rng), 0, Res_X),
        random_f32_between(xs32_rand(rng), 0, Res_Y)
    };
    return p;
}

Pixel_Buffer pixels_alloc(Buffer *buffer, u32 width, u32 height){
    Pixel_Buffer result = {
        .pixels = buffer_push_array(u32, buffer, width*height),
        .width  = width,
        .height = height,
        .line_advance = 0,
    };

    return result;
}

static u32 tint_color(u32 ar, u32 br){
    Vec4 a = v4_from_color(ar);
    Vec4 b = v4_from_color(br);

    f32 alpha = a.a * b.a;
    u32 result = color_from_v4(v4(a.r * b.r, a.g * b.g, a.b * b.b, alpha));
    return result;
}

static void blit_sprite(Pixel_Buffer sprite, Vec2 top_left, u32 tint, f32 z, Blit_Target *target){
    Pixel_Buffer *canvas = &target->color_buffer;

    int dest_x = (int)top_left.x;
    int dest_y = (int)top_left.y;
    int canvas_w = (int)canvas->width;
    int canvas_h = (int)canvas->height;

    bool inside_canvas = dest_x < canvas_w && dest_x + sprite.width >= 0
        && dest_y + sprite.height >= 0 && dest_y < canvas_h;
    if(!inside_canvas) return;

    int src_x = 0;
    if(dest_x < 0){
        src_x = -dest_x;
        dest_x = 0;
    }

    int src_y = 0;
    if(dest_y < 0){
        src_y = -dest_y;
        dest_y = 0;
    }

    assert(src_x < (int)sprite.width);
    assert(src_y < (int)sprite.height);
    int w = MIN(sprite.width - src_x, canvas.width - dest_x);
    int h = MIN(sprite.height - src_y, canvas.height - dest_y);

    u32 *src  = &sprite.data[src_x + src_y * sprite_w];
    u32 *dest = &canvas.data[dest_x + dest_y * canvas_w];
    u32 dest_stride = canvas_w - w;
    u32 src_stride  = sprite_w - w;

    for(int y = 0; y < h; y++){
        for(int x = 0; x < w; x++){
            u32 tinted_color = tint_color(color, *src++);
            *dest = blend_colors_premultiplied_alpha(tinted_color, *dest);
            dest++;
        }
        dest += dest_stride;
        src  += src_stride;
    }


    int min_x = MAX(0, dest_x);
    int min_y = MAX(0, dest_y);
    int max_x = MIN(dest_x + sprite.width, canvas_w);
    int max_y = MIN(dest_y + sprite.height, canvas_h);

    u32 *src   = sprite.pixels; // TODO: Sample from correct coordinates.
    u32 *dest  = &canvas->pixels[min_x + min_y * canvas_w];
    f32 *depth = &target->depth[min_x + min_y * canvas_w];
    u32 dest_stride = canvas_w - (max_x - min_x);
    u32 src_stride  = 0;

    for(int y = min_y; y < max_y; y++){
        for(int x = min_x; x < max_x; x++){
            // Only process pixels where the alpha is non-zero, since only those pixels are
            // visible
            if((*src) & 0xff000000){
                if(z > *depth){
                    *depth = z;
                    *dest = tint_color(tint, *src);
                }
            }

            src++;
            dest++;
            depth++;
        }
        dest  += dest_stride;
        depth += dest_stride;
        src  += src_stride;
    }
}

static void blit_clear(Blit_Target *target){
    Pixel_Buffer *cb = &target->color_buffer;

    assert(cb->line_advance == 0);
    u32 pixels_size = cb->width*cb->height*sizeof(u32);
    memset(cb->pixels, 0, pixels_size);
    memset(target->depth, 0, pixels_size);
}

typedef struct {
    u32 entity_index;
    f32 pos_y;
} Entity_Sort_Key;

static int sort_entities(const void *a, const void *b){
    Entity_Sort_Key *e0 = (Entity_Sort_Key *)a;
    Entity_Sort_Key *e1 = (Entity_Sort_Key *)b;
    int result = e0->pos_y < e1->pos_y;
    return result;
}

static void blit_to_backbuffer(Pixel_Buffer *pb){
    // TODO: This function doesn't take a stride or line advance. Should it?
    assert(pb->line_advance == 0);
    display_blit_to_backbuffer(pb->pixels, pb->width, pb->height, 0, 0);
}

int main(){
    Buffer memory = {g_memory, sizeof(g_memory)};
    Buffer scratch = {g_scratch, sizeof(g_scratch)};

    bool running = display_begin("Sowftare Rendering", Res_X, Res_Y, Display_Flag_Software_Render);

    Img_Pixels pixels = img_load_tga("bin/sw_char.tga", &memory, &scratch);

    Pixel_Buffer sprite = {
        .pixels = pixels.data,
        .width  = pixels.width,
        .height = pixels.height
    };

    Xorshift32 rng = xs32_seed(317383247);

    World world = {0};
    for_count(u32, i, Array_Len(world.entities)){
        Entity *e = &world.entities[i];
        Vec2 p = random_map_pos(&rng);
        e->color = color_from_v4(v4(
            random_percent(xs32_rand(&rng)),
            random_percent(xs32_rand(&rng)),
            random_percent(xs32_rand(&rng)),
            1
        ));
        e->pos  = p;
        e->dest = random_map_pos(&rng);
        e->extents = v2_muls(v2(sprite.width, sprite.height), 0.5f);
    }

    Blit_Target blit_target = {
        .color_buffer = pixels_alloc(&memory, Res_X, Res_Y),
        .depth        = buffer_push_array(f32, &memory, Res_X*Res_Y),
    };

    u64 timestamp_prev = os_timestamp_ns();

    Entity_Sort_Key *sort_keys = buffer_push_array(Entity_Sort_Key, &memory, Array_Len(world.entities));

    while(running){
        Event event;
        while(display_next_event(&event)){
            switch(event.type){
                default: break;

                case Event_Type_Window_Close:{
                    running = false;
                } break;

                case Event_Type_Mouse_Motion:{
                    Event_Mouse_Motion *motion = &event.mouse_motion;
                } break;

                case Event_Type_Key:{
                    Event_Key *key = &event.key;
                    running = key->id != Key_ID_Escape;
                } break;
            }
        }

        u64 timestamp_current = os_timestamp_ns();
        f32 dt = ns_to_sec(timestamp_current - timestamp_prev);
        timestamp_prev = timestamp_current;

        blit_clear(&blit_target);

        // Sort entities along the Y-axis. Entities further down the screen should be drawn
        // over higher entities.
        u32 entities_count = Array_Len(world.entities);
        for_count(u32, i, entities_count){
            sort_keys[i].pos_y = world.entities[i].pos.y;
            sort_keys[i].entity_index = i;
        }
        qsort(sort_keys, entities_count, sizeof(Entity_Sort_Key), sort_entities);

        for_count(u32, sort_index, entities_count){
            u32 entity_index = sort_keys[sort_index].entity_index;

            Entity *e = &world.entities[entity_index];

            f32 speed = 32.0f;
            Vec2 accel = v2_normalize(v2_sub(e->dest, e->pos));
            accel = v2_muls(accel, speed*dt);

            e->pos = v2_add(e->pos, v2_muls(e->vel, dt));
            e->vel = v2_add(e->vel, accel);
            e->vel = v2_sub(e->vel, v2_muls(e->vel, 0.01f));

            if(v2_dist_sq(e->pos, e->dest) < squared(2.0f)){
                e->dest = random_map_pos(&rng);
            }

            Vec2 p = v2_sub(e->pos, e->extents);
            blit_sprite(sprite, p, e->color, e->pos.y, &blit_target);
        }

        blit_to_backbuffer(&blit_target.color_buffer);

        display_flip_backbuffer();
        display_end_frame();
    }

    display_end();
    return 0;
}
