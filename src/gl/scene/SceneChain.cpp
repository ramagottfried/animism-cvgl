// Scene: chain planning — the names, the plan, lookups.
#include "gl/scene/Scene.hpp"
#include "gl/scene/SceneHelpers.hpp"
#include "gl/scene/StandardShaderSpecs.hpp"
#include <algorithm>
#include <cstring>
#include <iostream>
#include <sstream>

using scene_helpers::oscAddr;
using scene_plan::ChainEntry;
using scene_plan::EntryKind;
using scene_plan::Lookup;
using scene_plan::Names;
using scene_plan::Plan;

void Scene::warnOnce(const std::string &key, const std::string &message)
{
  if (m_warned.insert(key).second)
    std::cerr << "\033[1;33m[Scene] " << message << "\033[0m" << std::endl;
}

Names Scene::names() const
{
  std::lock_guard<std::mutex> lock(m_names_lock);
  return m_names;
}

std::vector<ChainEntry>
Scene::parseChain(const std::string &chain,
                  std::vector<std::pair<std::string, std::string>> &warnings) const
{
  static constexpr int kMaxTargets = 8;
  std::vector<ChainEntry> entries;
  auto refuse = [&](const std::string &word, const std::string &why)
  {
    warnings.emplace_back(oscAddr("chain ") + word,
                          oscAddr("chain") + ": '" + word + "' " + why + "; ignored");
  };
  auto listed = [&](const std::string &word)
  {
    return std::any_of(entries.begin(), entries.end(),
                       [&](const ChainEntry &e) { return e.name == word; });
  };
  auto startsWith = [](const std::string &word, const char *prefix)
  { return word.compare(0, std::strlen(prefix), prefix) == 0; };

  int targets = 0;
  std::istringstream in(chain);
  std::string word;
  while (in >> word)
  {
    EntryKind kind = EntryKind::Target;
    bool is_operation = true;
    int op = -1;
    if (word == LumakeyShaderSpec::tag::Name)
      kind = EntryKind::Lumakey;
    else if (word == MaskCombineShaderSpec::tag::Name)
      kind = EntryKind::MaskCombine;
    else if (word == FeedbackShaderSpec::tag::Name)
      kind = EntryKind::Feedback;
    else if (word == MixShaderSpec::tag::Name)
      kind = EntryKind::Mix;
    else if (const int q = m_operations.indexOf(word); q >= 0)
    {
      kind = EntryKind::User;
      op = q;
    }
    else
      is_operation = false;

    if (is_operation)
    {
      if (listed(word))
        refuse(word, "is already listed");
      else
        entries.push_back({word, kind, op});
      continue;
    }
    if (word == "screen")
    {
      refuse(word, "is implicit and last");
      continue;
    }
    if (word == MotionShaderSpec::tag::Name || startsWith(word, "cv_") ||
        startsWith(word, "camera"))
    {
      refuse(word, "is reserved");
      continue;
    }
    const bool name =
        std::all_of(word.begin(), word.end(), [](char c)
                    { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_'; });
    if (!name)
      refuse(word, "is not a name ([a-z0-9_]+)");
    else if (listed(word))
      refuse(word, "is already listed");
    else if (targets >= kMaxTargets)
      refuse(word, "is past the limit of " + std::to_string(kMaxTargets) + " targets");
    else
    {
      entries.push_back({word, EntryKind::Target});
      ++targets;
    }
  }
  return entries;
}

// What a name is, read by something at a position: earlier-only, with the sources readable
// anywhere.
Lookup Scene::texLookup(const std::string &name, int position,
                        const std::vector<ChainEntry> &chain) const
{
  Lookup r;
  if (name.empty())
    return r;
  if (name.compare(0, 3, "cv_") == 0 && m_sources.hasCvTex(name.substr(3)))
  {
    r.kind = Lookup::CvTex;
    return r;
  }
  if (name == "camera")
  {
    r.kind = Lookup::Camera;
    return r;
  }
  if (const int n = Sources::cameraIndex(name); n >= 0 && n < m_sources.cameraCount())
  {
    r.kind = Lookup::Camera;
    r.index = n;
    return r;
  }
  if (name == MotionShaderSpec::tag::Name)
  {
    r.kind = Lookup::Mask;
    r.index = maskIndex(name);
    return r;
  }
  for (size_t q = 0; q < chain.size(); ++q)
    if (chain[q].name == name)
    {
      r.kind = int(q) < position ? Lookup::Entry : Lookup::Refused;
      r.index = int(q);
      return r;
    }
  r.kind = (name == LumakeyShaderSpec::tag::Name || name == MaskCombineShaderSpec::tag::Name ||
            name == FeedbackShaderSpec::tag::Name || name == MixShaderSpec::tag::Name ||
            m_operations.indexOf(name) >= 0)
               ? Lookup::NotListed
               : Lookup::Unknown;
  return r;
}

Lookup Scene::maskLookup(const std::string &name, int position,
                         const std::vector<ChainEntry> &chain) const
{
  Lookup r;
  if (name.empty())
    return r;
  const int i = maskIndex(name);
  if (i < 0)
  {
    r.kind = Lookup::Unknown;
    return r;
  }
  if (m_masks[i].shader == CvMaskShaderSpec::tag::Name ||
      m_masks[i].shader == MotionShaderSpec::tag::Name)
  {
    r.kind = Lookup::Mask;
    r.index = i;
    return r;
  }
  r.kind = Lookup::NotListed;
  for (size_t q = 0; q < chain.size(); ++q)
    if (chain[q].name == name)
    {
      r.kind = int(q) < position ? Lookup::Entry : Lookup::Refused;
      r.index = int(q);
    }
  return r;
}

int Scene::consumerIndex(const Drawable *d) const
{
  for (int k = 0; k < kConsumers; ++k)
    if (&consumerDrawable(k) == d)
      return k;
  return -1;
}

// The marking is one pass from the screen back to entry 0: every read points earlier, so by the
// time it reaches an entry all of that entry's readers have marked it.
Plan Scene::plan(const Names &nm) const
{
  Plan p;
  p.chain = parseChain(nm.chain, p.warnings);
  const int n = p.screen();
  p.runs.assign(n, false);
  p.sources.assign(m_masks.size(), false);
  int feedback_at = -1;
  for (int i = 0; i < n; ++i)
    if (p.chain[i].kind == EntryKind::Feedback)
      feedback_at = i;
  if (feedback_at >= 0)
    p.runs[feedback_at] = true;
  for (int i = 0; i < n; ++i)
    if (p.chain[i].kind == EntryKind::User)
    {
      const UserOperations::Operation &op = m_operations.list()[p.chain[i].op];
      if (op.persistent() && op.compiled())
        p.runs[i] = true;
    }

  // Where each enabled drawable is drawn: the screen's position, or a listed target's.
  struct Drawn
  {
    const Drawable *d;
    std::vector<int> positions;
  };
  std::vector<Drawn> drawn;
  for (const auto &[name, d] : m_drawables)
  {
    if (!d.enabled)
      continue;
    const auto to = nm.to.find(name);
    std::istringstream words(to == nm.to.end() ? "screen" : to->second);
    Drawn dr{&d, {}};
    std::string word;
    while (words >> word)
    {
      int position = -1;
      if (word == "screen")
        position = n;
      else
        for (int q = 0; q < n; ++q)
          if (p.chain[q].kind == EntryKind::Target && p.chain[q].name == word)
            position = q;
      if (position < 0)
        p.warnings.emplace_back(oscAddr(d.osc_prefix + "/to " + word),
                                oscAddr(d.osc_prefix + "/to") + ": '" + word +
                                    "' is not a target in " + oscAddr("chain") +
                                    "; not drawn there");
      else if (std::find(dr.positions.begin(), dr.positions.end(), position) == dr.positions.end())
        dr.positions.push_back(position);
    }
    std::sort(dr.positions.begin(), dr.positions.end());
    drawn.push_back(std::move(dr));
  }

  bool motion = false;
  auto markTex = [&](const std::string &name, int position)
  {
    const Lookup l = texLookup(name, position, p.chain);
    switch (l.kind)
    {
    case Lookup::CvTex:
      p.cv_textures.insert(name.substr(3));
      break;
    case Lookup::Camera:
      if (l.index >= 0)
        p.cameras.insert(l.index);
      break;
    case Lookup::Mask:
      p.sources[l.index] = true;
      motion = true; // the only source mask a tex name reaches
      break;
    case Lookup::Entry:
      p.runs[l.index] = true;
      break;
    default:
      break;
    }
  };
  auto markMask = [&](const std::string &name, int position)
  {
    const Lookup l = maskLookup(name, position, p.chain);
    if (l.kind == Lookup::Mask)
    {
      p.sources[l.index] = true;
      if (m_masks[l.index].shader == CvMaskShaderSpec::tag::Name)
        p.cv_textures.insert(name.substr(3));
      else
        motion = true;
    }
    else if (l.kind == Lookup::Entry)
      p.runs[l.index] = true;
  };
  for (int position = n; position >= 0; --position)
  {
    if (position < n && !p.runs[position])
      continue;
    const EntryKind kind = position == n ? EntryKind::Target : p.chain[position].kind;
    switch (kind)
    {
    case EntryKind::Target:
      for (const Drawn &dr : drawn)
      {
        if (std::find(dr.positions.begin(), dr.positions.end(), position) == dr.positions.end())
          continue;
        const int k = consumerIndex(dr.d);
        if (k < 0)
          continue;
        markTex(nm.consumer(k), position);
        if (k < 4)
          markTex(nm.layer_mask[k], position);
      }
      break;
    case EntryKind::Lumakey:
      markTex(nm.lumakey_in, position);
      break;
    case EntryKind::MaskCombine:
      markMask(nm.combine_a, position);
      markMask(nm.combine_b, position);
      break;
    case EntryKind::Mix:
      markTex(nm.mix_a, position);
      markTex(nm.mix_b, position);
      markTex(nm.mix_mask, position);
      break;
    case EntryKind::User:
    {
      const UserOperations::Operation &op = m_operations.list()[p.chain[position].op];
      if (!op.compiled())
      {
        p.warnings.emplace_back(oscAddr("chain ") + op.name + " not compiled",
                                oscAddr("chain") + ": '" + op.name +
                                    "' is not compiled; it makes nothing");
        break;
      }
      for (const IsfInput &in : op.desc->inputs)
        if (in.type == IsfType::Image)
        {
          const auto it = nm.op_images.find(op.name + "/" + in.name);
          if (it != nm.op_images.end())
            markTex(it->second, position);
        }
      break;
    }
    case EntryKind::Feedback:
      for (int q = 0; q < position; ++q)
        if (p.chain[q].kind == EntryKind::Target && p.chain[q].name == nm.feedback_in)
          p.runs[q] = true;
      markMask(nm.pregain, position);
      markMask(nm.fb, position);
      break;
    }
  }

  const auto *fb = static_cast<const FeedbackShaderSpec::Attributes *>(m_feedback_attrs.get());
  p.flow = (feedback_at >= 0 && fb->amt != 0.0f) || motion;

  // The positions each drawable is drawn into that run; one that names only targets none of which
  // runs is drawn nowhere.
  for (const Drawn &dr : drawn)
  {
    std::vector<int> running;
    bool names_target = false;
    for (int position : dr.positions)
    {
      if (position < n)
        names_target = true;
      if (position == n || p.runs[position])
        running.push_back(position);
    }
    if (names_target && running.empty())
    {
      std::string targets;
      for (int position : dr.positions)
        targets += (targets.empty() ? "" : ", ") + p.chain[position].name;
      p.warnings.emplace_back(oscAddr(dr.d->osc_prefix + "/to unread"),
                              dr.d->osc_prefix + ": drawn only into " + targets +
                                  ", which nothing reads");
    }
    if (!running.empty())
      p.into[dr.d] = std::move(running);
  }
  return p;
}

bool Scene::flowInUse() const
{
  return plan(names()).flow;
}

std::set<std::string> Scene::cvTexturesInUse() const
{
  return plan(names()).cv_textures;
}

std::set<int> Scene::camerasInUse() const
{
  return plan(names()).cameras;
}

std::vector<std::string> Scene::targetChoices() const
{
  std::vector<std::string> out{""};
  std::vector<std::pair<std::string, std::string>> unused;
  for (const ChainEntry &e : parseChain(names().chain, unused))
    if (e.kind == EntryKind::Target)
      out.push_back(e.name);
  return out;
}

std::vector<std::string> Scene::texChoices() const
{
  std::vector<std::string> out{""};
  for (const auto &n : m_sources.cvTexNames())
    out.push_back("cv_" + n);
  for (const auto &m : m_masks)
    if (m.shader != CvMaskShaderSpec::tag::Name)
      out.push_back(m.name);
  out.push_back(FeedbackShaderSpec::tag::Name);
  out.push_back(MixShaderSpec::tag::Name);
  for (const UserOperations::Operation &op : m_operations.list())
    out.push_back(op.name);
  const std::vector<std::string> targets = targetChoices();
  out.insert(out.end(), targets.begin() + 1, targets.end());
  out.push_back("camera");
  for (int n = 0; n < m_sources.cameraCount(); ++n)
    out.push_back("camera_" + std::to_string(n));
  return out;
}
