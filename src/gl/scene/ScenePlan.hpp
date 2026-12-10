#pragma once

#include <cstdint>
#include <glad/glad.h>
#include <glm/glm.hpp>
#include <map>
#include <set>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

// The types Scene's chain planning and passes share: the names set on the scene, the parsed
// /chain, one frame's plan, a name's lookup, a resolved tex, one render's values.

class FillMesh;
struct Drawable;

namespace scene_plan
{
// The names and strings set on the scene: the mask names, each drawing consumer's tex (the four
// layers, the contour and the filled hull; consumer(k) takes them as 0-3, 4, 5), /chain and each
// drawable's /to.
struct Names
{
  std::string pregain, fb, combine_a, combine_b;
  std::string layer[4] = {"cv_display", "", "", ""};
  std::string contour, hull_filled;
  std::string layer_mask[4];
  std::string mix_a, mix_b, mix_mask; // /mix/a, /mix/b, /mix/amount/mask
  // An operation's image inputs: "<operation>/<NAME>" -> tex name ("" when absent).
  std::map<std::string, std::string> op_images;
  std::string chain = "_input lumakey mask_combine";
  std::string feedback_in = "_input", lumakey_in = "_input";
  std::map<std::string, std::string> to; // drawable name -> its /to
  std::string &consumer(int k)
  {
    return k < 4 ? layer[k] : (k == 4 ? contour : hull_filled);
  }
  const std::string &consumer(int k) const
  {
    return k < 4 ? layer[k] : (k == 4 ? contour : hull_filled);
  }
};

// One accepted word of /chain.
enum class EntryKind
{
  Target,
  Lumakey,
  MaskCombine,
  Feedback,
  Mix,
  User
};
struct ChainEntry
{
  std::string name;
  EntryKind kind;
  int op = -1; // User: the index in UserOperations::list()
};

// One frame's work, from the names and the enabled flags (GL thread; nothing caches it). An
// entry's position is its index in chain, and the screen's is chain.size().
struct Plan
{
  std::vector<ChainEntry> chain;
  std::vector<bool> runs;    // per entry: it is made this frame
  std::vector<bool> sources; // per Scene::m_masks entry: the source (cv_<name>, motion) is made
  // Per enabled drawable that draws somewhere: the positions it is drawn into that run (the
  // screen's always does).
  std::unordered_map<const Drawable *, std::vector<int>> into;
  bool flow = false;                 // the flow field is in use
  std::set<int> cameras;             // camera_<n> ids a running reader names
  std::set<std::string> cv_textures; // CV tex names (no "cv_") a running reader names
  std::vector<std::pair<std::string, std::string>> warnings; // (key, message)
  int screen() const
  {
    return int(chain.size());
  }
};

// What a name refers to, read at a position by earlier-only.
struct Lookup
{
  enum Kind
  {
    None,      // "" or nothing
    CvTex,     // a CV tex: cv_<name>
    Camera,    // index: the camera id, -1 for camera
    Mask,      // a source mask: index in Scene::m_masks
    Entry,     // a listed entry made before the position: index in the chain
    Refused,   // a listed entry at or after the position: index in the chain
    NotListed, // lumakey, mask_combine, feedback, mix or an operation, not in /chain
    Unknown
  } kind = None;
  int index = -1;
};

// A named tex as a reader at a position reads it.
struct TexRef
{
  int channels = 0; // 0 nothing, 1 mono, 2 mask, 3 colour
  bool premultiplied = false;
  GLuint id = 0;
  // Screen texcoords -> the image's, and the area of the image that is read (min.xy, max.xy in
  // image texcoords): the placement of a camera-space image's source. A screen-space one has the
  // identity and no bounds, so a read past its edge gets what the texture's wrap mode gives.
  glm::mat3 map{1.0f};
  glm::vec4 bounds{-1e9f, -1e9f, 1e9f, 1e9f};
};

// One render's values that its passes read, built at the top of Scene::render.
struct RenderInfo
{
  FillMesh &quad;         // the fullscreen quad every full-target pass draws
  double scene_time;      // dt summed over every render call, this one included
  float dt;               // seconds since the last render call
  glm::ivec2 screen_size; // in pixels
  GLuint no_color;        // a 1x1 transparent black texture, for a sampler with nothing to read
  uint64_t frame_index;   // render calls before this one
};
} // namespace scene_plan
