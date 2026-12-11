#pragma once

#include "gl/Framebuffer.hpp"
#include "gl/Shader.hpp"
#include "gl/scene/IsfOperation.hpp"
#include "gl/scene/ScenePlan.hpp"
#include "gl/scene/ShaderLibrary.hpp"
#include "params/IControllable.hpp"
#include <array>
#include <atomic>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

// The user operations: the .fs files in the shader folders, each a fullscreen pass that /chain
// lists by name, drawn into a target of its own. Owned by Scene, which resolves their image
// inputs. GL thread, except the value inputs' setters, which are plain values like
// ShaderSpec::Attributes.
class UserOperations
{
public:
  // A non-image input's value: float in v.x, color in v, point2D in v.xy, bool and long in i.
  struct Value
  {
    glm::vec4 v{0.0f};
    int i = 0;
  };
  struct Operation
  {
    std::string name;
    std::string path;                // canonical
    std::optional<IsfDesc> desc;     // none when the header did not load
    std::unique_ptr<Shader> program; // owned here, not the renderer's; null: not compiled
    // One entry per non-image input, by NAME, made by load and never changed in size: a parameter
    // holds a pointer to its entry.
    std::map<std::string, Value> values;
    // What it drew, at the screen's size: RGBA16F, or RGBA32F when persistent.
    std::unique_ptr<Framebuffer> target;
    // Persistent only: what it drew the frame before. run swaps the two.
    std::unique_ptr<Framebuffer> last;
    bool made = false; // target was written this frame
    // Persistent only, made by load: /clear was sent (any thread); the next run empties the pair.
    std::unique_ptr<std::atomic<bool>> clear_pending;

    bool persistent() const
    {
      return desc && desc->persistent;
    }

    bool compiled() const
    {
      return program && desc;
    }
  };

  // Every regular .fs directly in one of the library's folders that starts with an ISF-style
  // header (folders in order, names sorted within each). A name is refused if it is in owned, the
  // segments directly under Scene::kOscRoot that are already taken. Once, after library.init;
  // list() does not change size after it.
  void load(ShaderLibrary &library, const std::set<std::string> &owned);
  // Reloads each operation whose file is among changes.files (every one when the prelude changed;
  // a failure keeps the old program) and tells, once each, of a new .fs directly in a shader
  // folder.
  void applyChanges(const ShaderLibrary::Changes &changes, ShaderLibrary &library);

  // In load order; scene_plan::ChainEntry::op is an index in it.
  const std::vector<Operation> &list() const
  {
    return m_list;
  }
  // The index of the operation with that name, -1 if none.
  int indexOf(const std::string &name) const;

  // Each operation's inputs under /<name>/, in file order. An image input holds a tex name, which
  // is the scene's: image makes its parameter, from its key ("<operation>/<NAME>") and its
  // description.
  using ImageParameter =
      std::function<Parameter(const std::string &key, const std::string &description)>;
  std::vector<Parameter> parameters(const ImageParameter &image);

  // Empties every persistent operation's pair at its next run.
  void clearTrails();

  // The start of a render: no operation has drawn in it yet.
  void clearMade();
  // Frees the target (and last frame) of each operation that chain does not list.
  void freeUnlisted(const std::vector<scene_plan::ChainEntry> &chain);

  static constexpr int kImages = 8; // parseIsf refuses more image inputs
  // One operation's image inputs in file order; the rest hold no data.
  using Images = std::array<scene_plan::TexRef, kImages>;
  // Draws a compiled operation over the screen into its target; every pixel is written.
  void run(int index, const Images &images, const scene_plan::RenderInfo &info);
  // What the operation drew in the last render (in this one, once it has run); 0 if it did not.
  GLuint outputTexture(int index) const;

private:
  void reload(Operation &op, ShaderLibrary &library);

  std::vector<Operation> m_list;
  std::set<std::string> m_told_new; // new .fs files already reported
};
