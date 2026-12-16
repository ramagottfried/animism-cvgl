#include "lua/ffi/CVAnalysis_FFI.hpp"
#include "cv/AnalysisData.hpp"
#include "lua.hpp"
#include <iostream>
#include <string>

static const AnalysisData* check_analysis_data(lua_State* L, int index = 1) {
    void* userdata = luaL_checkudata(L, index, "cvgl.AnalysisData");
    return *static_cast<const AnalysisData**>(userdata);
}

// layer_stat_*(layer, contour): one stat of a layer over a contour (both 1-based). The layer is a
// name or an index; 0 for a layer or contour that is not there.
static int layer_stat(lua_State* L, double PixStats::*stat) {
    const AnalysisData* data = check_analysis_data(L);
    int l_idx = -1;
    if (lua_type(L, 2) == LUA_TSTRING) {
        if (data) {
            const std::string name = lua_tostring(L, 2);
            for (size_t i = 0; i < data->layer_names.size(); ++i) {
                if (data->layer_names[i] == name) {
                    l_idx = (int)i;
                    break;
                }
            }
        }
    } else {
        l_idx = luaL_checkinteger(L, 2) - 1;
    }
    int c_idx = luaL_checkinteger(L, 3) - 1;
    double val = 0;
    if (data && c_idx >= 0 && c_idx < data->ncontours && c_idx < data->pix_channel_stats.size() &&
        l_idx >= 0 && l_idx < data->pix_channel_stats[c_idx].size()) {
        val = data->pix_channel_stats[c_idx][l_idx].*stat;
    }
    lua_pushnumber(L, val);
    return 1;
}

// Special case for get_num_contours, which takes no contour_idx argument.
static int l_analysis_num_contours(lua_State* L) {
    const AnalysisData* data = check_analysis_data(L);
    lua_pushnumber(L, data ? data->ncontours : 0);
    return 1; // Number of return values
}

static int l_analysis_frame_time(lua_State* L) {
    const AnalysisData* data = check_analysis_data(L);
    lua_pushnumber(L, data ? std::chrono::duration<double>(data->frame_time.time_since_epoch()).count() : 0.0);
    return 1;
}

static int l_analysis_frame_interval(lua_State* L) {
    const AnalysisData* data = check_analysis_data(L);
    lua_pushnumber(L, data ? data->frame_interval : 0.0);
    return 1;
}

static int l_analysis_aspect(lua_State* L) {
    const AnalysisData* data = check_analysis_data(L);
    lua_pushnumber(L, data ? data->aspect : 0.0);
    return 1;
}

// Macro to generate the wrapper functions for properties that return a double.
#define LUA_ANALYSIS_GETTER(name, property) \
    static int l_analysis_##name(lua_State* L) { \
        const AnalysisData* data = check_analysis_data(L); \
        /* 1. Get the 1-based index from Lua. */ \
        int lua_idx = luaL_checkinteger(L, 2); \
        /* 2. Convert it to a 0-based C++ index. */ \
        int cpp_idx = lua_idx - 1; \
        /* 3. Perform bounds checking with the C++ index. */ \
        if (!data || cpp_idx < 0 || cpp_idx >= data->ncontours) { \
            lua_pushnumber(L, 0.0); \
        } else { \
        /* 4. Access the array with the correct 0-based index. */ \
            lua_pushnumber(L, data->property[cpp_idx]); \
        } \
        return 1; \
    }

#define LUA_ANALYSIS_GETTER_INT(name, property) \
    static int l_analysis_##name(lua_State* L) { \
        const AnalysisData* data = check_analysis_data(L); \
        int lua_idx = luaL_checkinteger(L, 2); \
        int cpp_idx = lua_idx - 1; \
        if (!data || cpp_idx < 0 || cpp_idx >= data->ncontours) { \
            lua_pushnumber(L, 0); \
        } else { \
            lua_pushnumber(L, data->property[cpp_idx]); \
        } \
        return 1; \
    }

LUA_ANALYSIS_GETTER_INT(parent, parent)
LUA_ANALYSIS_GETTER(contour_area, contour_area)
LUA_ANALYSIS_GETTER(hull_area, hull_area)
LUA_ANALYSIS_GETTER_INT(hull_count, hull_count)
LUA_ANALYSIS_GETTER(center_x, center_x)
LUA_ANALYSIS_GETTER(center_y, center_y)
LUA_ANALYSIS_GETTER(centroid_x, centroid_x)
LUA_ANALYSIS_GETTER(centroid_y, centroid_y)
LUA_ANALYSIS_GETTER(size_x, size_x)
LUA_ANALYSIS_GETTER(size_y, size_y)
LUA_ANALYSIS_GETTER(parimeter, parimeter)
LUA_ANALYSIS_GETTER(angle, angle)
LUA_ANALYSIS_GETTER(eccentricity, eccentricity)
LUA_ANALYSIS_GETTER(rotrect_minor, rotrect_minor)
LUA_ANALYSIS_GETTER(rotrect_major, rotrect_major)
LUA_ANALYSIS_GETTER(focus, focus)
LUA_ANALYSIS_GETTER(defect_dist_sum, defect_dist_sum)
LUA_ANALYSIS_GETTER_INT(defect_count, defect_count)
LUA_ANALYSIS_GETTER_INT(convex, convex)
LUA_ANALYSIS_GETTER(elongation, elongation)
LUA_ANALYSIS_GETTER(verticality, verticality)
LUA_ANALYSIS_GETTER(centroid_dist, centroid_dist)
LUA_ANALYSIS_GETTER(centroid_angle, centroid_angle)
LUA_ANALYSIS_GETTER(defect_rel_depthweight, defect_rel_depthweight)
LUA_ANALYSIS_GETTER(defect_rel_mean_angle, defect_rel_mean_angle)
LUA_ANALYSIS_GETTER(elapsed_contour, elapsed_contour)
LUA_ANALYSIS_GETTER(start_centroid_x, start_centroid_x)
LUA_ANALYSIS_GETTER(start_centroid_y, start_centroid_y)
LUA_ANALYSIS_GETTER(delta_centroid_x, delta_centroid_x)
LUA_ANALYSIS_GETTER(delta_centroid_y, delta_centroid_y)
LUA_ANALYSIS_GETTER(delta_centroid_dist, delta_centroid_dist)
LUA_ANALYSIS_GETTER(fill_ratio, fill_ratio)
LUA_ANALYSIS_GETTER(solidity, solidity)
LUA_ANALYSIS_GETTER(extent, extent)

LUA_ANALYSIS_GETTER_INT(id, id)

// Vector getters: a table of 1-based indices.
#define LUA_ANALYSIS_VECTOR_GETTER(name, property) \
    static int l_analysis_##name(lua_State* L) { \
        const AnalysisData* data = check_analysis_data(L); \
        lua_newtable(L); \
        if (data) { \
            for (size_t i = 0; i < data->property.size(); ++i) { \
                lua_pushinteger(L, data->property[i] + 1); /* +1 for Lua 1-based indexing */ \
                lua_rawseti(L, -2, i + 1); \
            } \
        } \
        return 1; \
    }


LUA_ANALYSIS_VECTOR_GETTER(noteOn_idx, noteOn_idx)
LUA_ANALYSIS_VECTOR_GETTER(sustain_idx, sustain_idx)
LUA_ANALYSIS_VECTOR_GETTER(noteOff_prev_idx, noteOff_prev_idx)

// prev_id holds IDs, not indices: values are not shifted to 1-based.
static int l_analysis_prev_id(lua_State* L) {
    const AnalysisData* data = check_analysis_data(L);
    lua_newtable(L);
    if (data) {
        for (size_t i = 0; i < data->prev_id.size(); ++i) {
            lua_pushinteger(L, data->prev_id[i]);
            lua_rawseti(L, -2, i + 1);
        }
    }
    return 1;
}




static int l_analysis_contour_points(lua_State* L) {
    const AnalysisData* data = check_analysis_data(L);

    int contour_index = luaL_checkinteger(L, 2);

    lua_newtable(L);
    int return_table_idx = lua_gettop(L);

    // contour_index is 1-based. Points are normalized to 0-1 with y flipped (up is +y), like
    // centroid_y.
    if (data && contour_index >= 1 && contour_index <= data->ncontours) {
        const auto& contour = data->contours[data->contour_idx[contour_index - 1]];
        float full_width = 2.f * data->halfW;
        float full_height = 2.f * data->halfH;

        if (full_width > 0 && full_height > 0) {
            for (int i = 0; i < contour.rows; ++i) {
                lua_newtable(L);

                float px = static_cast<float>(contour.at<cv::Point>(i).x);
                float py = static_cast<float>(contour.at<cv::Point>(i).y);

                lua_pushnumber(L, px / full_width);
                lua_setfield(L, -2, "x");

                lua_pushnumber(L, 1.f - (py / full_height));
                lua_setfield(L, -2, "y");

                lua_rawseti(L, return_table_idx, i + 1);
            }
        }
    }

    return 1;
}

// --- Point sets (docs/ml-models-plan.md R2, R9). The set is argument 2 by name; instance and point
// indices are 1-based. ---

static std::string known_sets(const AnalysisData* data) {
    std::string known;
    for (const PointSet& set : data->point_sets)
        known += (known.empty() ? "" : ", ") + set.name;
    return known;
}

// The set named by argument 2: nullptr when `data` is null or has no point sets at all (no CV ran:
// reads as empty); a Lua error when it has some and not this one.
static const PointSet* check_point_set(lua_State* L, const AnalysisData* data) {
    const char* name = luaL_checkstring(L, 2);
    if (!data || data->point_sets.empty())
        return nullptr;
    for (const PointSet& set : data->point_sets)
        if (set.name == name)
            return &set;
    {
        const std::string known = known_sets(data);
        lua_pushfstring(L, "analysis: no point set \"%s\". Known: %s", name, known.c_str());
    }
    lua_error(L); // does not return
    return nullptr;
}

static int l_analysis_num_instances(lua_State* L) {
    const AnalysisData* data = check_analysis_data(L);
    const PointSet* set = check_point_set(L, data);
    lua_pushinteger(L, set ? (lua_Integer)set->id.size() : 0);
    return 1;
}

static int l_analysis_num_points(lua_State* L) {
    const AnalysisData* data = check_analysis_data(L);
    const PointSet* set = check_point_set(L, data);
    lua_pushinteger(L, set ? (lua_Integer)set->point_names.size() : 0);
    return 1;
}

static int l_analysis_point_index(lua_State* L) {
    const AnalysisData* data = check_analysis_data(L);
    const PointSet* set = check_point_set(L, data);
    const char* name = luaL_checkstring(L, 3);
    if (!set) {
        lua_pushnil(L);
        return 1;
    }
    for (size_t k = 0; k < set->point_names.size(); ++k) {
        if (set->point_names[k] == name) {
            lua_pushinteger(L, (lua_Integer)k + 1);
            return 1;
        }
    }
    {
        std::string known;
        for (const std::string& n : set->point_names)
            known += (known.empty() ? "" : ", ") + n;
        lua_pushfstring(L, "analysis: %s has no point \"%s\". Known: %s", set->name.c_str(),
                        name, known.c_str());
    }
    return lua_error(L);
}

// point_x/point_y/point_score(set, i, k): 0 out of range.
static int point_value(lua_State* L, std::vector<float> PointSet::*field) {
    const AnalysisData* data = check_analysis_data(L);
    const PointSet* set = check_point_set(L, data);
    const lua_Integer i = luaL_checkinteger(L, 3) - 1;
    const lua_Integer k = luaL_checkinteger(L, 4) - 1;
    double v = 0;
    if (set && i >= 0 && (size_t)i < set->id.size() && k >= 0 &&
        (size_t)k < set->point_names.size())
        v = (set->*field)[(size_t)i * set->point_names.size() + (size_t)k];
    lua_pushnumber(L, v);
    return 1;
}

static int l_analysis_instance_id(lua_State* L) {
    const AnalysisData* data = check_analysis_data(L);
    const PointSet* set = check_point_set(L, data);
    const lua_Integer i = luaL_checkinteger(L, 3) - 1;
    lua_pushinteger(L, set && i >= 0 && (size_t)i < set->id.size() ? set->id[i] : -1);
    return 1;
}

static int l_analysis_instance_score(lua_State* L) {
    const AnalysisData* data = check_analysis_data(L);
    const PointSet* set = check_point_set(L, data);
    const lua_Integer i = luaL_checkinteger(L, 3) - 1;
    lua_pushnumber(L, set && i >= 0 && (size_t)i < set->score.size() ? set->score[i] : 0.0);
    return 1;
}

// The label's name, or nil when the set has no labels or i is out of range.
static int l_analysis_instance_label(lua_State* L) {
    const AnalysisData* data = check_analysis_data(L);
    const PointSet* set = check_point_set(L, data);
    const lua_Integer i = luaL_checkinteger(L, 3) - 1;
    if (set && !set->label_names.empty() && i >= 0 && (size_t)i < set->label.size() &&
        set->label[i] >= 0 && (size_t)set->label[i] < set->label_names.size())
        lua_pushstring(L, set->label_names[set->label[i]].c_str());
    else
        lua_pushnil(L);
    return 1;
}

static int l_analysis_box(lua_State* L) {
    const AnalysisData* data = check_analysis_data(L);
    const PointSet* set = check_point_set(L, data);
    const lua_Integer i = luaL_checkinteger(L, 3) - 1;
    const bool ok = set && i >= 0 && (size_t)i < set->box.size();
    for (int c = 0; c < 4; ++c)
        lua_pushnumber(L, ok ? set->box[i][c] : 0.0);
    return 4;
}

// instances_started / instances_continued: a table of 1-based indices; instances_ended: ids.
static int instance_list(lua_State* L, std::vector<int32_t> PointSet::*field) {
    const AnalysisData* data = check_analysis_data(L);
    const PointSet* set = check_point_set(L, data);
    lua_newtable(L);
    if (set)
        for (size_t n = 0; n < (set->*field).size(); ++n) {
            lua_pushinteger(L, (set->*field)[n] + 1);
            lua_rawseti(L, -2, n + 1);
        }
    return 1;
}

static int l_analysis_instances_ended(lua_State* L) {
    const AnalysisData* data = check_analysis_data(L);
    const PointSet* set = check_point_set(L, data);
    lua_newtable(L);
    if (set)
        for (size_t n = 0; n < set->ended_id.size(); ++n) {
            lua_pushinteger(L, set->ended_id[n]);
            lua_rawseti(L, -2, n + 1);
        }
    return 1;
}

static MapOSC* get_maposc_from_lua(lua_State* L, int index) {
    void* userdata = luaL_checkudata(L, index, "cvgl.MapOSC");
    return *static_cast<MapOSC**>(userdata);
}

static int l_analysis_populate_bundle(lua_State* L) {
    const AnalysisData* data = check_analysis_data(L, 1);
    MapOSC* bundle = get_maposc_from_lua(L, 2);
    
    if (data && bundle) {
        bundle->merge(data->getOSC());
    }
    return 0;
}

static const struct luaL_Reg analysis_methods[] = {
    { "populate_bundle", l_analysis_populate_bundle },
    { "contour_points", l_analysis_contour_points },

    // Point sets (points models)
    { "num_instances", l_analysis_num_instances },
    { "num_points", l_analysis_num_points },
    { "point_index", l_analysis_point_index },
    { "point_x", [](lua_State* L) -> int { return point_value(L, &PointSet::x); }},
    { "point_y", [](lua_State* L) -> int { return point_value(L, &PointSet::y); }},
    { "point_score", [](lua_State* L) -> int { return point_value(L, &PointSet::point_score); }},
    { "instance_id", l_analysis_instance_id },
    { "instance_score", l_analysis_instance_score },
    { "instance_label", l_analysis_instance_label },
    { "box", l_analysis_box },
    { "instances_started",
      [](lua_State* L) -> int { return instance_list(L, &PointSet::started_idx); }},
    { "instances_continued",
      [](lua_State* L) -> int { return instance_list(L, &PointSet::continued_idx); }},
    { "instances_ended", l_analysis_instances_ended },

    { "num_contours", l_analysis_num_contours },
    { "frame_time", l_analysis_frame_time },
    { "frame_interval", l_analysis_frame_interval },
    { "aspect", l_analysis_aspect },
    
    // Tracking Events
    { "noteOn_idx", l_analysis_noteOn_idx },
    { "sustain_idx", l_analysis_sustain_idx },
    { "noteOff_prev_idx", l_analysis_noteOff_prev_idx },
    { "prev_id", l_analysis_prev_id },


    // Properties
    { "parent", l_analysis_parent },
    { "contour_area", l_analysis_contour_area },
    { "hull_area", l_analysis_hull_area },
    { "hull_count", l_analysis_hull_count },
    { "center_x", l_analysis_center_x },
    { "center_y", l_analysis_center_y },
    { "centroid_x", l_analysis_centroid_x },
    { "centroid_y", l_analysis_centroid_y },
    { "size_x", l_analysis_size_x },
    { "size_y", l_analysis_size_y },
    { "parimeter", l_analysis_parimeter },
    { "angle", l_analysis_angle },
    { "eccentricity", l_analysis_eccentricity },
    { "rotrect_minor", l_analysis_rotrect_minor },
    { "rotrect_major", l_analysis_rotrect_major },
    { "focus", l_analysis_focus },
    { "defect_dist_sum", l_analysis_defect_dist_sum },
    { "defect_count", l_analysis_defect_count },
    { "convex", l_analysis_convex },
    { "elongation", l_analysis_elongation },
    { "verticality", l_analysis_verticality },
    { "centroid_dist", l_analysis_centroid_dist },
    { "centroid_angle", l_analysis_centroid_angle },
    { "defect_rel_depthweight", l_analysis_defect_rel_depthweight },
    { "defect_rel_mean_angle", l_analysis_defect_rel_mean_angle },
    { "elapsed_contour", l_analysis_elapsed_contour },
    { "start_centroid_x", l_analysis_start_centroid_x },
    { "start_centroid_y", l_analysis_start_centroid_y },
    { "delta_centroid_x", l_analysis_delta_centroid_x },
    { "delta_centroid_y", l_analysis_delta_centroid_y },
    { "delta_centroid_dist", l_analysis_delta_centroid_dist },
    { "fill_ratio", l_analysis_fill_ratio },
    { "solidity", l_analysis_solidity },
    { "extent", l_analysis_extent },
    { "id", l_analysis_id },
    
    // Dynamic Layer Accessors
    { "num_layers", [](lua_State* L) -> int {
        const AnalysisData* data = check_analysis_data(L);
        lua_pushinteger(L, data ? (int)data->layer_names.size() : 0);
        return 1;
    }},
    { "layer_name", [](lua_State* L) -> int {
        const AnalysisData* data = check_analysis_data(L);
        int idx = luaL_checkinteger(L, 2) - 1;
        if(data && idx >= 0 && idx < data->layer_names.size()) {
            lua_pushstring(L, data->layer_names[idx].c_str());
        } else {
            lua_pushnil(L);
        }
        return 1;
    }},
    { "layer_stat_mean", [](lua_State* L) -> int { return layer_stat(L, &PixStats::mean); }},
    { "layer_stat_var", [](lua_State* L) -> int { return layer_stat(L, &PixStats::variance); }},
    { "layer_stat_max", [](lua_State* L) -> int { return layer_stat(L, &PixStats::max); }},
    
    { NULL, NULL } // Sentinel
};

void CVAnalysis_FFI::init(lua_State* L) {
    luaL_newmetatable(L, "cvgl.AnalysisData");
    lua_pushvalue(L, -1);
    lua_setfield(L, -2, "__index");
    luaL_setfuncs(L, analysis_methods, 0);
    lua_pop(L, 1);
}
