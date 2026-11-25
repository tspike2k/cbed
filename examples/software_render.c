//------------------------------------------------------------------------------
// Authors:   tspike (github.com/tspike2k)
// Copyright: Copyright (c) 2025
// License:   Boost Software License 1.0 (https://www.boost.org/LICENSE_1_0.txt)
//------------------------------------------------------------------------------

#include "cbed/common.c"
#include "cbed/files.c"
#include "cbed/img.c"
#include "cbed/math.c"
#include "cbed/random.c"
#include "cbed/display.h"
#include "cbed/os.c"

#define Res_X 1024
#define Res_Y 576

// TODO: Doesn't
typedef struct{
    u32 *pixels;
    u32  width;
    u32  height;
    u32  line_advance;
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

u8 g_memory[8*1024*1024];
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

    int start_x = (int)top_left.x;
    int start_y = (int)top_left.y;

    bool inside_canvas = start_x + sprite.width >= 0 && start_x < canvas->width
                      && start_y + sprite.height >= 0 && start_y < canvas->height;
    if(!inside_canvas) return;

    int min_x = MAX(0, start_x);
    int min_y = MAX(0, start_y);
    int max_x = MIN(start_x + (int)sprite.width, (int)canvas->width);
    int max_y = MIN(start_y + (int)sprite.height, (int)canvas->height);

    int canvas_w = (int)canvas->width;

    u32 *src   = sprite.pixels; // TODO: Sample from correct coordinates.
    u32 *dest  = &canvas->pixels[min_x + min_y * canvas_w];
    f32 *depth = &target->depth[min_x + min_y * canvas_w];
    u32 dest_stride = canvas_w - (max_x - min_x);
    u32 src_stride  = 0;

    for(int y = min_y; y < max_y; y++){
        for(int x = min_x; x < max_x; x++){
            if((*src) & 0x000000ff){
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
        // TODO: Random color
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
