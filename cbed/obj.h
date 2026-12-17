//------------------------------------------------------------------------------
// Authors:   tspike (github.com/tspike2k)
// Copyright: Copyright (c) 2026
// License:   Boost Software License 1.0 (https://www.boost.org/LICENSE_1_0.txt)
//------------------------------------------------------------------------------

/*
TODO:
    - Support groups
    - Support materials
    - Support objects
    - Generate normals if file contains none.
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

#define Obj_Vertices_Per_Face 3

typedef struct{
    s32 position_index;
    s32 texture_index;
    s32 normal_index;
} Obj_Face_Vertex;

typedef struct {
    Obj_Face_Vertex vertex[Obj_Vertices_Per_Face];
} Obj_Face;

typedef struct Obj_Group Obj_Group;
struct Obj_Group{
    Obj_Group *next;

    String    names;
    u32       material_index;
    u32       faces_count;
    Obj_Face *faces;
};

typedef struct{
    // TODO: Implement this!
} Obj_Material;

typedef struct{
    u32           materials_count;
    Obj_Material *materials;
    Obj_Group     groups;

    // Vertex attributes
    u32   positions_count;
    Vec4 *positions;
    u32   textures_count;
    Vec3 *textures;
    u32   normals_count;
    Vec3 *normals;
    u32   colors_count;
    Vec3 *colors;
} Obj_Parsed;

typedef u16 Obj_Index;

typedef struct{
    u32              index_count;
    Obj_Index       *index;
    u32              vertex_count;
    Obj_Face_Vertex *vertex;
} Obj_Mesh;

#define obj_iterate_groups(iter, obj_parsed) \
  for(Obj_Group *iter = &obj_parsed.groups; iter; iter = iter->next)

Cbed_API bool obj_parse_file(Obj_Parsed *obj, const char *file_name, Buffer* memory);
Cbed_API Obj_Mesh obj_convert_group(Obj_Parsed *obj, Obj_Group *group, Buffer *memory, Buffer *scratch);
Cbed_API Obj_Vertex obj_convert_face_vertex(Obj_Parsed *obj, Obj_Face_Vertex v);

#endif // CBED_OBJ_H
