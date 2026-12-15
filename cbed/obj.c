//------------------------------------------------------------------------------
// Authors:   tspike (github.com/tspike2k)
// Copyright: Copyright (c) 2026
// License:   Boost Software License 1.0 (https://www.boost.org/LICENSE_1_0.txt)
//------------------------------------------------------------------------------

#include "obj.h"
#include "files.h"

typedef struct{
    s32 position_index;
    s32 texture_index;
    s32 normal_index;
} Obj_Face_Vertex;

typedef struct {
    Obj_Face_Vertex vertex[3];
} Obj_Face;

typedef struct Obj_Parsed_Group Obj_Parsed_Group;
struct Obj_Parsed_Group{
    Obj_Parsed_Group *next;

    String    names;
    u32       faces_count;
    Obj_Face *faces;
};

typedef struct{
    Obj_Parsed_Group groups;

    u32   positions_count;
    Vec4 *positions;
    u32   textures_count;
    Vec3 *textures;
    u32   normals_count;
    Vec3 *normals;
    u32   colors_count;
    Vec3 *colors;
} Obj_Parsed;

static String obj__eat_until_whitespace(String *reader){
    String result = *reader;

    while(reader->size && !char_is_whitespace(reader->text[0])){
        reader->text++;
        reader->size--;
    }
    result.size = reader->text - result.text;
    return result;
}

static String obj__eat_between_whitespace(String *reader){
    while(reader->size && char_is_whitespace(reader->text[0])){
        reader->text++;
        reader->size--;
    }

    String result = obj__eat_until_whitespace(reader);
    return result;
}

static bool obj__is_group_cmd(String cmd){
    bool result = false;

    if(str_match(cmd, str_lit("o"))){
        result = true;
    }

    return result;
}

static u32 obj__parse_attributes(String line, f32 *data, u32 data_max, bool *errors){
    // We return the total number of attributes found, even if it's more than the maximum
    // in order to signal the caller that the line with the vertex attributes appears to
    // be malformed.
    u32 count = 0;
    while(line.size){
        String s = obj__eat_between_whitespace(&line);
        if(count < data_max){
            data[count] = str_to_f32(s.text, s.size, errors);
        }
        count++;
    }
    return count;
}

static void obj__parse_face_vertex(Obj_Face_Vertex *v, String *reader, bool *errors){
    bool error = false;

    String cmd = obj__eat_between_whitespace(reader);
    String str0 = str_eat_until_char(&cmd, '/', 1);
    String str1 = str_eat_until_char(&cmd, '/', 1);
    String str2 = str_eat_until_char(&cmd, '/', 1);

    v->position_index = str_to_int(str0.text, str0.size, errors);
    if(str1.size){
        v->texture_index = str_to_int(str1.text, str1.size, errors);
    }
    if(str2.size){
        v->normal_index = str_to_int(str2.text, str2.size, errors);
    }
}

// NOTE: A negative face index means the index is relative to the last attribute of the
// corrosponding type that has been parsed in the obj file. Here, highest_index is an index
// directly into one of the attributes arrays in Obj_Parsed. This means it is indexed starting
// at zero, while obj_index is indexed starting at one.
//
// TODO: Test this to make sure it works!
static void obj__force_absolute_face_index(s32 *obj_index, s32 highest_index, bool *errors){
    if(*obj_index < 0){
        if(-(*obj_index) < highest_index + 1){
            *obj_index = highest_index + 1 + *obj_index;
        }
        else{
            *errors = true;
        }
    }
}

Cbed_API bool obj__parse_source(Obj_Parsed *obj, const char *file_name, String source, Buffer* memory){
    if(!source.size) return false;

    memset(obj, 0, sizeof(Obj_Parsed));

    Obj_Parsed_Group *group = &obj->groups;

    //
    // To parse an OBJ file, we take two passes. This pass counts each vertex, texture, normal,
    // and face commands in the source file and allocates space for each of them.
    //
    String reader = source;
    while(reader.size){
        String line = str_eat_line(&reader);

        String cmd = obj__eat_between_whitespace(&line);
        if(str_match(cmd, str_lit("v"))){
            obj->positions_count++;
            obj->colors_count++;
        }
        else if(str_match(cmd, str_lit("vn"))){
            obj->normals_count++;
        }
        else if(str_match(cmd, str_lit("vt"))){
            obj->textures_count++;
        }
        else if(str_match(cmd, str_lit("f"))){
            group->faces_count++;
        }
        else if(obj__is_group_cmd(cmd)){
            group->faces = buffer_push_array(Obj_Face, memory, group->faces_count);
            group->next = buffer_push_type(Obj_Parsed_Group, memory);
            group = group->next;
        }
    }

    obj->positions = buffer_push_array(Vec4, memory, obj->positions_count);
    obj->textures  = buffer_push_array(Vec3, memory, obj->textures_count);
    obj->normals   = buffer_push_array(Vec3, memory, obj->normals_count);
    obj->colors    = buffer_push_array(Vec3, memory, obj->colors_count);
    group->faces   = buffer_push_array(Obj_Face, memory, group->faces_count);

    //
    // This is the second pass of parsing. Here we actually parse vertex attributes and faces.
    //
    u32 v_index = 0, vt_index = 0, vn_index = 0, f_index = 0, line_number = 0;
    f32 attributes[6];
    group = &obj->groups;

    reader = source;
    bool errors = false;
    while(reader.size && !errors){
        String line = str_eat_line(&reader);
        line_number++;

        String cmd = obj__eat_until_whitespace(&line);
        if(str_match(cmd, str_lit("v"))){
            u32 count = obj__parse_attributes(line, attributes, Array_Len(attributes), &errors);

            Vec4 *pos   = &obj->positions[v_index];
            Vec3 *color = &obj->colors[v_index];
            v_index++;
            // There are at least three different ways to define a "v" entry in an OBJ file:
            // - 3 floats: x, y, z vertex positions
            // - 4 floats: x, y, z, w vertex positions
            // - 6 floats: x, y, z vertex positions and r, g, b color values.
            // If unspecified, w defaults to 1.
            if(count == 3){
                *pos   = v4(attributes[0], attributes[1], attributes[2], 1);
                *color = v3(1, 1, 1);
            }
            else if(count == 4){
                *pos   = v4(attributes[0], attributes[1], attributes[2], attributes[3]);
                *color = v3(1, 1, 1);
            }
            else if(count == 6){
                *pos   = v4(attributes[0], attributes[1], attributes[2], 1);
                *color = v3(attributes[3], attributes[4], attributes[5]);
            }
            else{
                fmt_msg("OBJ parse error in file {0}: expected 3, 4, or 6 attributes for v command at line {1}.\n", fmt_cstr(file_name), fmt_i(line_number));
                errors = true;
            }
        }
        else if(str_match(cmd, str_lit("vn"))){
            u32 count = obj__parse_attributes(line, attributes, Array_Len(attributes), &errors);
            if(count == 3){
                obj->normals[vn_index++] = v3(attributes[0], attributes[1], attributes[2]);
            }
            else{
                fmt_msg("OBJ parse error in file {0}: expected 3 attributes for vn command at line {1}.\n", fmt_cstr(file_name), fmt_i(line_number));
                errors = true;
            }
        }
        else if(str_match(cmd, str_lit("vt"))){
            u32 count = obj__parse_attributes(line, attributes, Array_Len(attributes), &errors);
            Vec3 *vt = &obj->textures[vt_index++];

            if(count == 1){
                *vt = v3(attributes[0], 0, 0);
            }
            else if(count == 2){
                *vt = v3(attributes[0], attributes[1], 0);
            }
            else if(count == 3){
                *vt = v3(attributes[0], attributes[1], attributes[2]);
            }
            else{
                fmt_msg("OBJ parse error in file {0}: expected 1, 2, or 3 attributes for vt command at line {1}.\n", fmt_cstr(file_name), fmt_i(line_number));
                errors = true;
            }
        }
        else if(str_match(cmd, str_lit("f"))){
            assert(f_index < group->faces_count);
            Obj_Face *face = &group->faces[f_index];
            for_count(u32, i, 3){
                Obj_Face_Vertex *v = &face->vertex[0];
                obj__parse_face_vertex(v, &line, &errors);

                // NOTE: This handle relative indeces. See comment on obj__force_absolute_face_index
                // for more information.
                obj__force_absolute_face_index(&v->position_index, v_index,  &errors);
                obj__force_absolute_face_index(&v->texture_index,  vt_index, &errors);
                obj__force_absolute_face_index(&v->normal_index,   vn_index, &errors);

                if(errors){
                    fmt_msg("OBJ parse error in file {0}: bad relative face index on line {1}.\n", fmt_cstr(file_name), fmt_i(line_number));
                }

            }
            // TODO: Error out if there are more than three faces on the mesh. We only support
            // triangles here.
            assert(line.size == 0);
        }
        else if(obj__is_group_cmd(cmd)){
            group = group->next;
            f_index = 0;
        }
    }

    return !errors;
}

Cbed_API bool obj_load_mesh_from_file(Obj_Mesh *mesh, const char *file_name, Buffer* memory, Buffer *scratch){
    Obj_Parsed obj;

    String source = file_read_into_memory(file_name, scratch);
    if(!obj__parse_source(&obj, file_name, source, scratch)) return false;




    return true;
}



#if 0

Cbed_API bool obj_parse_file(Obj_Data *obj, const char *file_name, Buffer *dest, Buffer* scratch){
    size_t scratch_frame = buffer_frame_begin(scratch);

    assert(sizeof(obj->internal) >= sizeof(Obj__Internal));
    Obj__Internal *internal = (Obj__Internal *)&obj->internal[0];

    String reader = file_read_into_memory(file_name, scratch);
    bool error = reader.size == 0;
    obj__scan_and_allocate(obj, reader, dest);

    size_t v_index  = 0;
    size_t vt_index = 0;
    size_t vn_index = 0;
    size_t f_index  = 0;

    u32 line_count = 0;
    while(reader.size && !error){
        String line = str_eat_line(&reader);
        line_count++;
        String cmd = obj__eat_between_whitespace(&line);

        if(str_match(cmd, str("v"))){
            assert(v_index < internal->v_count);
            Obj__V *v = &internal->v[v_index++];
            v->count = obj__parse_f32_line(line, v->data, Array_Len(v->data), &error);

            if(v->count != 3 && v->count != 4 && v->count != 6){
                // TODO: Error handling (report and propogate)
                error = true;
            }
        }
        else if(str_match(cmd, str("vn"))){
            assert(vn_index < internal->vn_count);
            Obj__3F *vn = &internal->vn[vn_index++];
            size_t count = obj__parse_f32_line(line, vn->data, Array_Len(vn->data), &error);
            if(count != 3){
                error = true;
                // TODO: Error handling (report and propogate)
            }
        }
        else if(str_match(cmd, str("vt"))){
            assert(vt_index < internal->vt_count);
            Obj__3F *vt = &internal->vt[vt_index++];
            size_t count = obj__parse_f32_line(line, vt->data, Array_Len(vt->data), &error);

            // NOTE: If the v and w components default to 0 if not specified.
            // We don't have to set manually as the buffer allocation cleared the memory
            // to zero for us already.
            if(count != 1 && count != 2 && count != 3){
                error = true;
            }
        }
        else if(str_match(cmd, str("f"))){
            assert(f_index < obj->faces_count);
            Obj__Face *f = &internal->faces[f_index++];
            // TODO: Report and error out if there are more vertices defined for a face
            // than we can handle? This seems to be allowed in the OBJ "spec."
            u32 vertex_count = 0;
            while(line.size && vertex_count < Array_Len(f->vertex)){
                Obj__Face_Vertex *fv = &f->vertex[vertex_count++];
                if(!obj__parse_face_vertex(fv, &line)){
                    // TODO: Report error? We probably will from within obj__parse_face_vertex...
                    error = true;
                }
            }

            if(vertex_count != 3 && vertex_count != 4){
                // TODO: Report error
                error = true;
            }

            // TODO: Check to make sure vertex attributes are consistent. For instance, each
            // face should have a valid position index, and the other attributes should be
            // consistently ommited or not.

            // TODO: Pre-check indeces to make sure they're within a valid range
        }
    }

    buffer_frame_end(scratch, scratch_frame);
    return !error;
}

static size_t obj__resolve_index(s32 index, size_t count){
    assert(index != 0);
    size_t result = 0;

    // TODO: Negative indeces means we are using relatives offset from the end of the array.
    // Implement this.
    assert(index > 0);

    result = index - 1;

    // NOTE: This should never happen once we pre-checked the indeces during the parsing phase.
    assert(result < count);
    return result;
}

Cbed_API Obj_Polygon obj_polygon_from_face(Obj_Data *obj, size_t face_index){
    assert(sizeof(obj->internal) >= sizeof(Obj__Internal));
    Obj__Internal *internal = (Obj__Internal *)&obj->internal[0];

    assert(face_index < obj->faces_count);
    Obj__Face *face = &internal->faces[face_index];

    Obj_Polygon result = {0};
    result.vertex_count = 3;

    // If the index for the fourth vertex position is non-zero, this means we have quad.
    if(face->vertex[3].v_index != 0){
        result.vertex_count = 4;
    }

    for_u32(i, result.vertex_count){
        Obj_Vertex *dest    = &result.vertex[i];
        Obj__Face_Vertex *src = &face->vertex[i];

        size_t v_index  = obj__resolve_index(src->v_index, internal->v_count);
        Obj__V *v = &internal->v[v_index];

        dest->position = v4(v->data[0], v->data[1], v->data[2], 1);
        if(v->count == 4){
            dest->position.w = v->data[3];
        }
        else if(v->count == 6){
            result.flags |= Obj_Flag_Color;

            dest->color = v3(v->data[3], v->data[4], v->data[5]);
        }
        else if(v->count != 3){
            assert(0);
        }

        if(src->vt_index != 0){
            result.flags |= Obj_Flag_Texture;

            size_t vt_index = obj__resolve_index(src->vt_index, internal->vt_count);
            Obj__3F vt = internal->vt[vt_index];
            dest->texture = v3(vt.data[0], vt.data[1], vt.data[2]);
        }

        if(src->vn_index != 0){
            result.flags |= Obj_Flag_Normal;

            size_t vn_index = obj__resolve_index(src->vn_index, internal->vn_count);
            Obj__3F vn = internal->vn[vn_index];
            dest->normal = v3(vn.data[0], vn.data[1], vn.data[2]);
        }
    }

    return result;
}

#endif
