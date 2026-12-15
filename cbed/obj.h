//------------------------------------------------------------------------------
// Authors:   tspike (github.com/tspike2k)
// Copyright: Copyright (c) 2026
// License:   Boost Software License 1.0 (https://www.boost.org/LICENSE_1_0.txt)
//------------------------------------------------------------------------------

/*
TODO: The data we give the user should be almost ready for using directly by the GPU. We should
pass the user a linked list of Obj_Objects. An Obj_Object contains an array of Obj_Vertices and
an array of u16 indeces. These indeces will be zero-based. The index buffer could be passed
directly to the GPU. But the vertex data would likely need to be changed.

    - Support groups
    - Support materials
    - Support objects
*/

#ifndef CBED_OBJ_H
#define CBED_OBJ_H

#include "common.h"
#include "math.h"

// The texture, normal and color fields are all optional; test Obj_Polygon.flags to see if they
// are defined for this polygon.
typedef struct{
    Vec4 position;
    Vec3 texture;
    Vec3 normal;
    Vec3 color;
} Obj_Vertex;

typedef struct Obj_Group Obj_Group;
struct Obj_Group{
    Obj_Group *next;

    u32         material_index;
    u32         vertex_count;
    Obj_Vertex *vertex;
    u32         index_count;
    Obj_Vertex *index;
};

typedef struct{
    // TODO: Implement this!
} Obj_Material;

typedef struct{
    u32            materials_count;
    Obj_Material  *materials;
    Obj_Group      groups;
} Obj_Mesh;

Cbed_API bool obj_load_mesh_from_file(Obj_Mesh *mesh, const char *file_name, Buffer* memory, Buffer *scratch);

#if 0

enum{
    Obj_Flag_Texture  = (1 << 0),
    Obj_Flag_Normal   = (1 << 1),
    Obj_Flag_Color    = (1 << 2),
    Obj_Flag_Material = (1 << 3)
};

typedef struct{
    // TODO: Add material settings
} Obj_Material;

typedef struct Obj_Object Obj_Object;
struct Obj_Object{
    Obj_Object *next;

    Obj_Material material;

    u32         flags;
    u32         vertex_count;
    Obj_Vertex *vertex;
    u32         index_count;
    u16        *index;
};

typedef struct{
    // TODO: Should faces be seperated by groups/material/etc?
    size_t faces_count;
    u8 internal[128];
} Obj_Data;



Cbed_API Obj_Object *obj_parse_file(const char *file_name, Buffer *dest, Buffer* scratch);

#endif

#endif // CBED_OBJ_H
