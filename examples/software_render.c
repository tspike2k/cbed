//------------------------------------------------------------------------------
// Authors:   tspike (github.com/tspike2k)
// Copyright: Copyright (c) 2025
// License:   Boost Software License 1.0 (https://www.boost.org/LICENSE_1_0.txt)
//------------------------------------------------------------------------------

#include "cbed/common.c"
#include "cbed/files.c"
#include "cbed/img.c"
#include "cbed/display.h"

#define Res_X 1024
#define Res_Y 576

// TODO: Doesn't
typedef struct{
    u32 *pixels;
    u32  width;
    u32  height;
    u32  line_advance;
} Pixel_Buffer;

Pixel_Buffer pixels_alloc(Buffer *buffer, u32 width, u32 height){
    Pixel_Buffer result = {
        .pixels = buffer_push_array(u32, buffer, width*height),
        .width  = width,
        .height = height,
        .line_advance = 0,
    };

    return result;
}

u8 g_memory[4*1024*1024];
u8 g_scratch[4*1024*1024];

int main(){
    Buffer memory = {g_memory, sizeof(g_memory)};
    Buffer scratch = {g_scratch, sizeof(g_scratch)};

    bool running = display_begin("Sowftare Rendering", Res_X, Res_Y, 0);

    Img_Pixels pixels = img_load_tga("bin/sw_char.tga", &memory, &scratch);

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

        display_flip_backbuffer();
        display_end_frame();
    }

    display_end();
    return 0;
}
