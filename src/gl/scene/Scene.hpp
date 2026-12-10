#pragma once

#include "gl/Drawable.hpp"
#include "params/IControllable.hpp"
#include "gl/scene/IsfOperation.hpp"
#include "gl/Transform2D.hpp"
#include "gl/ShaderSpec.hpp"
#include "cv/AnalysisData.hpp"
#include "gl/scene/ContourGeometryExtractor.hpp"
#include "gl/Framebuffer.hpp"
#include "gl/Renderer.hpp"
#include "gl/Screen.hpp"
#include "gl/Shader.hpp"
#include "gl/FillMesh.hpp"
#include "gl/Texture.hpp"
#include <efsw/efsw.hpp>
#include <functional>
#include <map>
#include <memory>
#include <atomic>
#include <mutex>
#include <opencv2/opencv.hpp>
#include <opencv2/video/tracking.hpp>
#include <optional>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

/**
 * @class Scene
 * @brief The renderable world: every Drawable, ShaderSpec and shader program, the CV and camera
 * textures, and the /gl/chain compositing that render() runs.
 */
class Scene : public IControllable
{
public:
  // The built-in drawables' names.
  struct object
  {
    static constexpr const char *Frame = "frame";
    static constexpr const char *Layer[4] = {"layer_1", "layer_2", "layer_3", "layer_4"};
    static constexpr const char *AutoContour = "auto_contour";
    static constexpr const char *AutoHull = "auto_hull";
    static constexpr const char *AutoHullFilled = "auto_hull_filled";
    static constexpr const char *AutoMinRect = "auto_min_rect";
    static constexpr const char *LuaShape = "lua_shape";
    static constexpr const char *LuaBezier = "lua_bezier";
    static constexpr const char *DefectLines = "defect_lines";
    static constexpr const char *DefectDots = "defect_dots";
  };

  // The root of every address the scene registers: "/gl/<name>/...".
  static constexpr const char *kOscRoot = "/gl";

  Scene() = default;
  ~Scene() override;

  // shader_paths: shader folders in priority order; a built-in's file is the first
  // <folder>/<file> that exists. screen_size is the screen's size in pixels, fixed from here on.
  // False if it exceeds the GPU's limits, or a built-in has no file or fails to compile.
  bool init(const std::vector<std::string> &shader_paths, glm::ivec2 screen_size);

  // User operations: every regular .fs directly in a shader folder that starts with an ISF-style
  // header (folders in order, names sorted within each). A name is refused if it is a segment the
  // scene already owns directly under kOscRoot. GL thread, once, after init() and before
  // getParameters(); m_ops does not change size after it.
  void loadOperations();

  // Reload on save: one watcher over every shader folder (recursive). A change is noted on the
  // watcher's thread and acted on at the start of the next render. Call after loadOperations().
  void watchShaders();
  // Notes a changed file for the next render; any thread. Tests call it without a watcher.
  void shaderFileChanged(const std::string &path);

  // /chain lists the targets and operations in run order; each drawable is drawn into the targets
  // /<prefix>/to names, and the screen comes last. The scene binds and clears its own screen and
  // leaves framebuffer 0 bound. dt is the seconds since the last render. Every source's placement
  // is computed here, from /video/<n>/fit and /video/<n>/area, the screen's size and the images'
  // sizes.
  void render(float dt);

  // The camera that the analysis frame, the CV textures, the flow field and the geometry come
  // from, and the analysis frame's size. A size with a zero component is unknown: the source is
  // unplaced. GL thread.
  void setAnalysisCamera(int camera_id, glm::ivec2 size);
  // The analysed source's camera 0-1 -> screen 0-1 map as of the last render; nullopt when unplaced.
  const std::optional<Transform2D> &analysisToScreen() const
  {
    return m_analysis_to_screen;
  }

  // The screen itself, for the recorder to read back. Only after init.
  Screen &screen()
  {
    return *m_screen;
  }

  // The GL texture holding the named tex as of the last render (a target, feedback or a mask:
  // RGBA16F premultiplied, RGBA32F premultiplied, RG8); 0 when it has none (not made then).
  // "screen" is the resolved screen, RGBA8.
  GLuint getTexture(const std::string &name) const;

  // A new camera frame, captured at captureSeconds (BGR or single-channel 8-bit, as
  // setAnalysisFrame takes). Feeds the flow pass when flowInUse(), otherwise makes flow forget its
  // frames. Call from the GL thread before render.
  void newCameraFrame(const cv::UMat &frame, double captureSeconds);

  // The flow field texture (RG16F, camera texcoords per second); 0 until flow has allocated it.
  GLuint flowFieldTexture() const;

  // The built-in parameters, then each operation's inputs under /<name>/.
  std::vector<Parameter> getParameters() override;

  // --- Drawable Management ---
  void registerDrawable(const DrawableConfig &config);

  // --- Property Setters ---
  void setEnabled(const std::string &name, bool is_enabled);

  // --- CV textures (named by the layers and fills) ---
  // The tex names the CV side may publish, without "cv_". Call after init() (it reads the cvmask
  // spec) and before getParameters(), which reads them for the tex and mask choices. Each name
  // also becomes a cv_<name> mask, first in the table, in the order given.
  void setCvTexNames(std::vector<std::string> names);
  // The latest set (GL thread): uploads each tex once, however many layers name it, and marks every
  // known name the set lacks as absent.
  void setCvTextures(const CvTexMap &textures);
  // The known tex names (no "cv_") that a drawable or stage that runs names (see Plan).
  std::set<std::string> cvTexturesInUse() const;

  // --- Camera textures ---
  // The number of configured cameras: makes the camera_<n> slots and names, and the /video/<n>/fit
  // and /video/<n>/area parameters. Call after init() and before getParameters(), beside
  // setCvTexNames.
  void setCameraCount(int n);
  // GL thread: the analysed frame (the `camera` tex, which `frame` shows) and camera id's newest
  // frame (camera_<id>). BGR or single-channel 8-bit; an empty Mat, or another channel count,
  // leaves the tex with no data.
  void setAnalysisFrame(const cv::Mat &frame);
  void setCameraFrame(int id, const cv::Mat &frame);
  // The camera ids that a drawable or stage that runs names as camera_<n>.
  std::set<int> camerasInUse() const;

  // --- High-Level Updaters ---
  void updateFromAnalysis(const AnalysisResults &results, float resize_factor);
  void uploadAllStatic();
  void uploadAllDynamic();

  void clearDynamic() const;

  void updateGeometry(const std::string &name,
                      const std::vector<std::vector<cv::Point2f>> &polygons, float half_w,
                      float half_h, float resize_factor, bool closed = true);
  void updateWithQuad(const std::string &name, const cv::Rect2f &normalized_rect,
                      const cv::Rect2f &tex_coords = cv::Rect2f(0.f, 0.f, 1.f, 1.f));
  void updateWithBezier(const std::string &name, const std::vector<cv::Point2f> &control_points,
                        int resolution, float half_w, float half_h, float resize_factor);

private:
  void defineShaderSpecs();
  bool loadShaders();
  std::vector<Parameter> builtInParameters();
  // The canonical path of the first <folder>/<rel> that is a regular file, "" when none; a later
  // folder holding it too prints one line naming both (once per rel).
  std::string resolveShaderFile(const std::string &rel);
  void reportMissingShaderFile(const std::string &rel, const std::string &what) const;
  void sortDrawables();

  std::unique_ptr<Renderer> m_renderer;

  std::unordered_map<std::string, std::unique_ptr<ShaderSpec>> m_shader_specs;
  std::unordered_map<std::string, std::unique_ptr<Shader>> m_shaders;
  // The folders init() was given, in priority order.
  std::vector<std::string> m_shader_paths;
  std::map<std::string, std::string> m_resolved; // rel -> resolveShaderFile's answer
  // engine/isf_prelude.glsl: its resolved path and text, put into every operation's source.
  std::string m_prelude_path, m_prelude;
  // Built-in spec name -> (vertex, fragment) resolved paths, canonical.
  std::map<std::string, std::pair<std::string, std::string>> m_builtin_files;

  std::unordered_map<std::string, Drawable> m_drawables;
  std::vector<const Drawable *> m_draw_order_cache;
  std::vector<const Drawable *> m_pass_list; // scratch: one pass's drawables
  // Set by the /order setter on any thread; cleared by render() before it sorts, so an order set
  // during the sort is sorted next frame.
  std::atomic<bool> m_draw_order_dirty{true};


  ContourGeometryExtractor m_geometry_extractor;

  // The loop (the feedback stage): its attributes (the /feedback/ parameters) and a fullscreen quad
  // that every full-target pass draws.
  std::unique_ptr<ShaderSpec::Attributes> m_feedback_attrs;
  std::unique_ptr<FillMesh> m_quad;

  // GPU flow on camera frames, feeding the loop's displace. The /flow/ parameters live in
  // m_flow_attrs; the targets are made when a frame arrives, sized by it.
  std::unique_ptr<ShaderSpec::Attributes> m_flow_attrs;
  std::unique_ptr<FlowTargets> m_flow;
  cv::Ptr<cv::DISOpticalFlow> m_dis; // method 2, created on first use
  bool m_flow_pending = false; // a frame arrived that render has not consumed
  bool m_field_valid = false;  // the field holds a result
  double m_field_time = 0.0;   // scene time the field was written
  double m_scene_time = 0.0;   // dt summed on every render call
  void forgetFlow();
  void runFlowPass();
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
    std::string chain = "input lumakey mask_combine";
    std::string feedback_in = "input", lumakey_in = "input";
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
  static constexpr int kConsumers = 6;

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
    int op = -1; // User: the index in m_ops
  };
  // The accepted entries of a /chain string, in order; the refused words' warnings (key, message).
  std::vector<ChainEntry>
  parseChain(const std::string &chain,
             std::vector<std::pair<std::string, std::string>> &warnings) const;

  // One frame's work, from the names and the enabled flags (GL thread; nothing caches it). An
  // entry's position is its index in chain, and the screen's is chain.size().
  struct Plan
  {
    std::vector<ChainEntry> chain;
    std::vector<bool> runs;    // per entry: it is made this frame
    std::vector<bool> sources; // per m_masks entry: the source (cv_<name>, motion) is made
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
  Plan plan(const Names &names) const;

  // What a name refers to, read at a position by earlier-only.
  struct Lookup
  {
    enum Kind
    {
      None,      // "" or nothing
      CvTex,     // a CV tex: cv_<name>
      Camera,    // index: the camera id, -1 for camera
      Mask,      // a source mask: index in m_masks
      Entry,     // a listed entry made before the position: index in the chain
      Refused,   // a listed entry at or after the position: index in the chain
      NotListed, // lumakey, mask_combine, feedback, mix or an operation, not in /chain
      Unknown
    } kind = None;
    int index = -1;
  };
  Lookup texLookup(const std::string &name, int position,
                   const std::vector<ChainEntry> &chain) const;
  Lookup maskLookup(const std::string &name, int position,
                    const std::vector<ChainEntry> &chain) const;
  int consumerIndex(const Drawable *d) const; // -1 when d is not a consumer

  // The loop is listed and displace/amt is not 0, or motion is needed.
  bool flowInUse() const;

  // A mask producer: its shader, attributes (the /<name>/ parameters) and the RG8 target it draws
  // into, at the screen's size. The target is made when the pass first runs.
  struct MaskProducer
  {
    std::string name;   // the mask name: a producer's own, or cv_<tex name>
    std::string shader; // the shader spec it runs: its own name, or cvmask for a CV entry
    std::unique_ptr<ShaderSpec::Attributes> attrs;
    std::unique_ptr<Framebuffer> target;
    bool made = false; // made this frame (cleared at the start of every render)
  };
  // In table order: the cv_<name> masks, lumakey, motion, mask_combine.
  std::vector<MaskProducer> m_masks;
  std::unique_ptr<Framebuffer> m_absent_mask; // 1x1 RG8 holding (1, 0): no data
  std::unique_ptr<Framebuffer> m_no_color;    // 1x1 RGBA8 holding (0, 0, 0, 0)
  // The names, written by their parameters on any thread, read on the GL thread, copied once per
  // use by names(). Every scene warning is printed once per key (an address and a name).
  mutable std::mutex m_names_lock;
  Names m_names;
  std::set<std::string> m_warned;
  void warnOnce(const std::string &key, const std::string &message);
  Names names() const; // a copy, under the lock
  MaskProducer *findMask(const std::string &name);
  const MaskProducer *findMask(const std::string &name) const;
  int maskIndex(const std::string &name) const; // index in m_masks, -1 if none

  // A target: an RGBA16F premultiplied framebuffer at the screen's size.
  struct Target
  {
    std::unique_ptr<Framebuffer> fb;
    bool made = false; // made this frame
  };
  std::map<std::string, Target> m_targets;
  // The loop's buffer pair (RGBA32F, so that v * k still fades at any brightness and decay): one is
  // written each frame, the other holds last frame's. Made when the loop first runs.
  std::unique_ptr<Framebuffer> m_loop[2];
  int m_loop_n = 0;
  bool m_loop_made = false; // written this frame
  // The mix operation's output (RGBA16F, at the screen's size): made when mix first runs, freed
  // when it is not listed.
  std::unique_ptr<Framebuffer> m_mix;
  bool m_mix_made = false; // written this frame
  std::unique_ptr<ShaderSpec::Attributes> m_mix_attrs;
  // A user operation's non-image input: float in v.x, color in v, point2D in v.xy, bool and long
  // in i. Plain, like ShaderSpec::Attributes: set on any thread, read on the GL thread.
  struct UserValue
  {
    glm::vec4 v{0.0f};
    int i = 0;
  };
  struct UserOperation
  {
    std::string name;
    std::string path;                        // canonical
    std::optional<IsfDesc> desc;             // none when the header did not load
    std::unique_ptr<Shader> program;     // owned here, not the renderer's; null: not compiled
    // One entry per non-image input, by NAME, made by loadOperations and never changed in size:
    // a parameter holds a pointer to its entry.
    std::map<std::string, UserValue> values;
    std::unique_ptr<Framebuffer> target; // RGBA16F at the screen's size
    bool made = false;                       // written this frame
  };
  std::vector<UserOperation> m_ops;

  // Reload. The listener is declared before the watcher so the watcher, whose destructor joins
  // its thread, is destroyed first.
  class ShaderFileListener : public efsw::FileWatchListener
  {
  public:
    explicit ShaderFileListener(Scene *scene) : m_scene(scene)
    {
    }
    void handleFileAction(efsw::WatchID watchid, const std::string &dir,
                          const std::string &filename, efsw::Action action,
                          std::string oldFilename) override;

  private:
    Scene *m_scene;
  };
  std::unique_ptr<ShaderFileListener> m_shader_listener;
  std::unique_ptr<efsw::FileWatcher> m_shader_watcher;
  std::mutex m_reload_lock;
  std::set<std::string> m_changed_files; // guarded by m_reload_lock
  std::set<std::string> m_told_new;      // new .fs files already reported; GL thread
  void applyShaderChanges();
  void reloadBuiltIn(const std::string &name);
  // Re-reads the operation's file and recompiles it; false when the old program stays.
  void reloadOperation(UserOperation &op);
  bool isOperation(const std::string &name) const;
  uint64_t m_frame_index = 0; // render calls so far
  void syncTargets(const Plan &plan);
  void runUserPass(UserOperation &op, const Names &names, const Plan &plan, int position, float dt);
  void runLoopPass(const Names &names, const Plan &plan, int position, float dt, bool fresh);
  void runMixPass(const Names &names, const Plan &plan, int position);
  // Runs lumakey or mask_combine (at position) or a source mask (position -1).
  void runMaskPass(MaskProducer &mask, const Names &names, const Plan &plan, int position,
                   bool fresh);
  // The target of the mask a reader names, at its position: 0 for no mask, with a warning (once)
  // for a name that cannot be read.
  GLuint resolveMask(const std::string &name, const std::string &address, const Plan &plan,
                     int position, const std::string &reader);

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
  // reader: what the name is read from ("input, which this drawable draws into", "lumakey"),
  // drawable: whether that is a drawable (for the wording of the warning).
  TexRef resolveTex(const std::string &name, const std::string &address, const Plan &plan,
                    int position, const std::string &reader, bool drawable);
  // Sets each consumer drawn into the entry at position: its attributes and external_texture.
  void resolveConsumers(const Names &names, const Plan &plan, int position);
  Drawable &consumerDrawable(int k);
  const Drawable &consumerDrawable(int k) const;
  static std::string consumerAddress(int k);
  // The tex names a reader may name, in order: "", cv_<name>, the GL masks, feedback, mix, the
  // operations, the targets /chain lists, camera, camera_<n>. And "" and the targets, for /feedback/in.
  std::vector<std::string> texChoices() const;
  using Field = std::function<std::string &(Names &)>;
  using Choices = std::function<std::vector<std::string>()>;
  // A parameter holding a tex name: the field of m_names it reads and writes, under m_names_lock.
  Parameter nameParam(std::string address, const std::string &description, const Choices &choices,
                      Field field);
  std::vector<Parameter> operationParameters();
  std::vector<std::string> targetChoices() const;
  glm::ivec2 m_screen_size{0, 0}; // the screen's size, fixed at init
  std::unique_ptr<Screen> m_screen;
  // Each source's placement: set by /video/<id>/fit and /video/<id>/area (any thread, under
  // m_placement_lock) and read by render.
  struct Placement
  {
    Fit fit = Fit::Fit;
    glm::vec4 area{0.0f, 0.0f, 1.0f, 1.0f}; // x, y, w, h in screen 0-1, top-left origin
  };
  mutable std::mutex m_placement_lock;
  std::vector<Placement> m_placements;        // by camera id
  Placement placementOf(int camera_id) const; // the default for an id with no entry
  // The analysed source, set by setAnalysisCamera (GL thread) and placed in every render. A
  // camera-space image is read through the placement of the source it came from.
  int m_analysis_camera = -1;
  glm::ivec2 m_analysis_size{0, 0};
  // This render's maps, set at the top of render. Each area is the copy its transform was made
  // from: OSC can change a placement mid-render, so every reader in one render uses the copy.
  std::optional<Transform2D> m_analysis_to_screen; // nullopt: unplaced
  glm::vec4 m_analysis_area{0.0f, 0.0f, 1.0f, 1.0f};
  std::vector<std::optional<Transform2D>> m_camera_to_screen; // by camera id: camera_<n>'s
  std::vector<glm::vec4> m_camera_areas;                      // by camera id
  // Camera-space velocity -> screen-space, from the analysis camera's map.
  glm::mat2 m_vel_to_screen{1.0f};

  // CV textures: the known names, a scene-owned texture for each and the channel count of its
  // latest upload (0 = absent from the latest set).
  struct CvTexSlot
  {
    std::unique_ptr<Texture> texture;
    int channels = 0;
  };
  std::vector<std::string> m_cv_tex_names;
  std::map<std::string, CvTexSlot> m_cv_textures;
  // Camera textures: the analysed frame, and each camera's newest. channels is that of the latest
  // upload (0 = no data).
  struct CameraSlot
  {
    std::unique_ptr<Texture> texture;
    int channels = 0;
    glm::ivec2 size{0, 0}; // of the latest upload
  };
  CameraSlot m_display_slot;
  std::vector<CameraSlot> m_camera_slots;
  static void uploadSlot(CameraSlot &slot, const cv::Mat &frame);
  // n in camera_<n>, -1 when the name is not exactly that (nothing is parsed: camera_01 is
  // unknown); the count is not checked.
  static int cameraIndex(const std::string &name);

  // Defect parameters. Plain, like ShaderSpec::Attributes: set on any thread, read on the GL
  // thread.
  DefectStyle m_defect;

  // Pending Lua geometry state
  std::vector<cv::Point2f> m_lua_shape_points;
  std::vector<cv::Point2f> m_lua_bezier_points;
  int m_lua_bezier_resolution = 32;
  bool m_lua_shape_dirty = false;
  bool m_lua_bezier_dirty = false;
  std::mutex m_lua_geometry_lock; // Protects Lua geometry state

public:
  // Apply any pending Lua geometry updates (call from render thread)
  void applyLuaGeometry();
};