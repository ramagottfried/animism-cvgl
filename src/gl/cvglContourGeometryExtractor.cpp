#include "cvglContourGeometryExtractor.h"
#include "cvglScene.hpp"
#include "cvglStandardObject.h"
#include <glm/glm.hpp>

namespace
{
// The drawable's mesh as a T, or nullptr if the drawable is missing, disabled, or its mesh is
// some other type.
template <typename T>
T *enabledMesh(std::unordered_map<std::string, Drawable> &drawables, const char *name)
{
  const auto it = drawables.find(name);
  if (it == drawables.end() || !it->second.enabled)
    return nullptr;
  return dynamic_cast<T *>(it->second.mesh.get());
}
} // namespace

void cvglContourGeometryExtractor::build(const AnalysisData &data,
                                         std::unordered_map<std::string, Drawable> &drawables,
                                         float resize_factor, const DefectStyle &defects)
{
  const float half_w = data.halfW;
  const float half_h = data.halfH;

  using object = cvglScene::object;
  auto *contour_mesh = enabledMesh<cvglStandardObject>(drawables, object::AutoContour);
  auto *hull_filled_mesh = enabledMesh<cvglStandardObject>(drawables, object::AutoHullFilled);
  auto *hull_line_mesh = enabledMesh<cvglObjectBase>(drawables, object::AutoHull);
  auto *minrect_mesh = enabledMesh<cvglObjectBase>(drawables, object::AutoMinRect);
  auto *defect_line_mesh = enabledMesh<cvglStandardObject>(drawables, object::DefectLines);
  auto *defect_dot_mesh = enabledMesh<cvglStandardObject>(drawables, object::DefectDots);

  // Contours, hulls and rects are collected here and handed to their mesh's update() in one
  // batch below; defects are written straight into their meshes inside the loop.
  std::vector<cv::Mat> contours;
  std::vector<cv::Mat> hulls;
  std::vector<cv::RotatedRect> rects;
  if (contour_mesh)
    contours.reserve(data.contour_idx.size());
  if (hull_line_mesh || hull_filled_mesh)
    hulls.reserve(data.contour_idx.size());
  if (minrect_mesh)
    rects.reserve(data.contour_idx.size());

  for (size_t i = 0; i < data.contour_idx.size(); ++i)
  {
    const int c_id = data.contour_idx[i];
    if (c_id < 0 || c_id >= data.contours.size())
      continue;
    const cv::Mat &contour = data.contours[c_id];

    if (contour_mesh)
      contours.push_back(contour);
    if ((hull_line_mesh || hull_filled_mesh) && i < data.hullP_vec.size())
      hulls.push_back(data.hullP_vec[i]);
    if (minrect_mesh && i < data.minRect_vec.size())
      rects.push_back(data.minRect_vec[i]);

    if (contour.empty() || i >= data.defects_vec.size() || !(defect_line_mesh || defect_dot_mesh))
      continue;

    const cv::Point *pts = (const cv::Point *)contour.data;
    const int npts = (int)contour.total();

    // A defect is (start index, end index, farthest point index, depth * 256).
    for (const auto &d : data.defects_vec[i])
    {
      const int start_idx = d[0];
      const int end_idx = d[1];
      const int far_idx = d[2];
      const float depth = (float)d[3] / 256.f;
      if (depth < defects.min_depth || far_idx >= npts)
        continue;

      const cv::Point p_far = pts[far_idx];

      if (defect_dot_mesh)
      {
        const float radius = defects.dot_radius * resize_factor;
        const glm::vec2 center((p_far.x / (half_w * 2.f)) * 2.f - 1.f,
                               1.f - (p_far.y / (half_h * 2.f)) * 2.f);
        defect_dot_mesh->addCircle(center, radius / half_w, radius / half_h, 24);
      }

      if (defect_line_mesh && start_idx < npts && end_idx < npts)
      {
        const float width = defects.line_width * resize_factor;
        defect_line_mesh->addQuadLine(pts[start_idx], p_far, half_w, half_h, width);
        defect_line_mesh->addQuadLine(p_far, pts[end_idx], half_w, half_h, width);
      }
    }
  }

  if (contour_mesh)
    contour_mesh->update(contours, half_w, half_h, resize_factor, true);
  if (hull_filled_mesh)
    hull_filled_mesh->update(hulls, half_w, half_h, resize_factor, true);
  if (hull_line_mesh)
    hull_line_mesh->update(hulls, half_w, half_h, resize_factor, true);
  if (minrect_mesh)
    minrect_mesh->update(rects, half_w, half_h, resize_factor);
}
