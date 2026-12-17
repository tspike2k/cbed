//------------------------------------------------------------------------------
// Authors:   tspike (github.com/tspike2k)
// Copyright: Copyright (c) 2026
// License:   Boost Software License 1.0 (https://www.boost.org/LICENSE_1_0.txt)
//------------------------------------------------------------------------------

#include "obj.h"
#include "files.h"

typedef struct{
    u32              capacity;
    u32              count;
    Obj_Face_Vertex *data;
} Obj_Face_Vertex_Set;

typedef struct{
    Obj_Mesh mesh;

    Buffer *scratch;
    Buffer  scratch_restore;
    Obj_Group *group;
} Obj_Mesh_Internal;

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
    // in order to signal the caller that the line containing the vertex attributes appears to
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

Cbed_API bool obj_parse_file(Obj_Parsed *obj, const char *file_name, Buffer* memory){
    memset(obj, 0, sizeof(*obj));

    String source = file_read_into_memory(file_name, memory);

    if(!source.size) return false;

    Obj_Group *group = &obj->groups;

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
            group->next = buffer_push_type(Obj_Group, memory);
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

        // TODO: Check to make sure vertex attributes are consistent. For instance, each
        // face should have a valid position index, and the other attributes should be
        // consistently ommited or not.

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
            Obj_Face *face = &group->faces[f_index++];
            for_count(u32, i, Obj_Vertices_Per_Face){
                Obj_Face_Vertex *v = &face->vertex[i];

                //
                // Parse the face vertices
                //
                String fv_info = obj__eat_between_whitespace(&line);
                String str0 = str_eat_until_char(&fv_info, '/', 1);
                String str1 = str_eat_until_char(&fv_info, '/', 1);
                String str2 = str_eat_until_char(&fv_info, '/', 1);

                v->position_index = str_to_int(str0.text, str0.size, &errors);
                if(str1.size){
                    v->texture_index = str_to_int(str1.text, str1.size, &errors);
                }
                if(str2.size){
                    v->normal_index = str_to_int(str2.text, str2.size, &errors);
                }

                // Handle relative face vertex indeces. See comment on
                // obj__force_absolute_face_index for more information.
                //
                // TODO: Pre-check indeces to make sure they're within a valid range
                obj__force_absolute_face_index(&v->position_index, v_index,  &errors);
                obj__force_absolute_face_index(&v->texture_index,  vt_index, &errors);
                obj__force_absolute_face_index(&v->normal_index,   vn_index, &errors);

                if(errors){
                    fmt_msg("OBJ parse error in file {0}: bad relative face index on line {1}.\n", fmt_cstr(file_name), fmt_i(line_number));
                    break;
                }
            }

            // Check to make sure there are no un-processed face vertices left on the line.
            // If there are, we error out.
            str_skip_whitespace(&line);
            if(line.size != 0){
                fmt_msg("OBJ parse error in file {0}: face command on line {1} seems to have more than three vertices. This loader only supports triangles.\n", fmt_cstr(file_name), fmt_i(line_number));
                errors = true;
                break;
            }
        }
        else if(obj__is_group_cmd(cmd)){
            group = group->next;
            f_index = 0;
        }
    }

    return !errors;
}

static u32 obj__face_vertex_set_add(Obj_Face_Vertex_Set *set, Obj_Face_Vertex v){
    bool found_entry = false;
    u32 result = 0;
    for_count(u32, i, set->count){
        Obj_Face_Vertex entry = set->data[i];
        if(entry.position_index == v.position_index
        && entry.texture_index  == v.texture_index
        && entry.normal_index   == v.normal_index){
            found_entry = true;
            result = i;
            break;
        }
    }

    if(!found_entry){
        assert(set->count < set->capacity);
        result = set->count;
        set->data[set->count++] = v;
    }

    return result;
}

Cbed_API Obj_Mesh obj_convert_group(Obj_Parsed *obj, Obj_Group *group, Buffer *memory, Buffer *scratch){
    Obj_Mesh mesh = {0};

    u32 max_face_vertex_count = group->faces_count * Obj_Vertices_Per_Face;
    mesh.index = buffer_push_array(Obj_Index, memory, max_face_vertex_count);

    Obj_Face_Vertex_Set vertex_set = {0};
    vertex_set.capacity = max_face_vertex_count;
    vertex_set.data = buffer_push_array(Obj_Face_Vertex, scratch, vertex_set.capacity);

    for_count(u32, face_index, group->faces_count){
        Obj_Face *face = &group->faces[face_index];
        for_count(u32, i, Obj_Vertices_Per_Face){
            assert(mesh.index_count < max_face_vertex_count); // Sanity check.
            mesh.index[mesh.index_count++] = (Obj_Index)obj__face_vertex_set_add(
                &vertex_set, face->vertex[i]
            );
        }
    }

    mesh.vertex       = vertex_set.data;
    mesh.vertex_count = vertex_set.count;

    return mesh;
}

Cbed_API Obj_Vertex obj_convert_face_vertex(Obj_Parsed *obj, Obj_Face_Vertex v){
    Obj_Vertex result;

    if(v.position_index){
        result.position = obj->positions[v.position_index-1];
        result.color    = obj->colors[v.position_index-1];
    }
    else{
        // TODO: We should probably have a way to report an error here. All vertices need
        // a spatial position.
        assert(0);
    }

    if(v.texture_index){
        result.texture = obj->textures[v.texture_index-1];
    }
    else{
        result.texture = v3(0, 0, 0);
    }

    if(v.normal_index){
        result.normal = obj->normals[v.normal_index-1];
    }
    else{
        result.normal = v3(0, 0, 0);
    }

    return result;
}
