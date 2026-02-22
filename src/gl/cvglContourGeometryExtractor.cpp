#include "cvglContourGeometryExtractor.h"
#include "cvglStandardObject.h"
#include <glm/glm.hpp>
#include "cvglScene.hpp"

void cvglContourGeometryExtractor::build(const AnalysisData& data, std::unordered_map<std::string, Drawable>& drawables, float resize_factor, float line_width, float dot_radius, float min_depth)
{
    float half_w = data.halfW;
    float half_h = data.halfH;

    // Fetch enabled meshes
    cvglStandardObject* mesh_contour = nullptr;
    cvglStandardObject* mesh_hull_filled = nullptr;
    cvglObjectBase* mesh_hull_line = nullptr; // Note: AutoHull uses cvglLineObject, which derives from ObjectBase
    cvglObjectBase* mesh_minrect = nullptr;   // Uses cvglLineObject
    cvglStandardObject* mesh_defect_lines = nullptr;
    cvglStandardObject* mesh_defect_dots = nullptr;

    if (drawables.count(cvglScene::object::AutoContour) && drawables.at(cvglScene::object::AutoContour).enabled)
        mesh_contour = dynamic_cast<cvglStandardObject*>(drawables.at(cvglScene::object::AutoContour).mesh.get());

    if (drawables.count(cvglScene::object::AutoHullFilled) && drawables.at(cvglScene::object::AutoHullFilled).enabled)
        mesh_hull_filled = dynamic_cast<cvglStandardObject*>(drawables.at(cvglScene::object::AutoHullFilled).mesh.get());
        
    if (drawables.count(cvglScene::object::AutoHull) && drawables.at(cvglScene::object::AutoHull).enabled)
        mesh_hull_line = drawables.at(cvglScene::object::AutoHull).mesh.get();

    if (drawables.count(cvglScene::object::AutoMinRect) && drawables.at(cvglScene::object::AutoMinRect).enabled)
        mesh_minrect = drawables.at(cvglScene::object::AutoMinRect).mesh.get();

    if (drawables.count(cvglScene::object::DefectLines) && drawables.at(cvglScene::object::DefectLines).enabled)
        mesh_defect_lines = dynamic_cast<cvglStandardObject*>(drawables.at(cvglScene::object::DefectLines).mesh.get());

    if (drawables.count(cvglScene::object::DefectDots) && drawables.at(cvglScene::object::DefectDots).enabled)
        mesh_defect_dots = dynamic_cast<cvglStandardObject*>(drawables.at(cvglScene::object::DefectDots).mesh.get());

    // Fallback logic for line objects that don't triangulate directly in the single loop
    // AutoHull and AutoMinRect are currently cvglLineObjects, which use the virtual update() block approach.
    // For maximum pass-efficiency, ideally they'd be standard quads, but since they are LineExtrude,
    // we can either add to them vertex by vertex, or just use their existing fast batch .update().
    // Given the task is about standard defects matching, let's keep the existing batch vectors for them
    // and rely on the single loop for Defect generation, or dispatch the single loop for Standard meshes.

    // To keep it simple, we rely on the object's update() if it's not a StandardObject. 
    // Wait, the goal was a single iteration. Let's do the single iteration for what we can build directly here.

    std::vector<cv::Mat> filtered_contours; 
    if (mesh_contour) filtered_contours.reserve(data.contour_idx.size());
    std::vector<cv::Mat> filtered_hulls;
    if (mesh_hull_line || mesh_hull_filled) filtered_hulls.reserve(data.contour_idx.size());
    std::vector<cv::RotatedRect> filtered_rects;
    if (mesh_minrect) filtered_rects.reserve(data.contour_idx.size());

    // Single loop
    for (size_t i = 0; i < data.contour_idx.size(); ++i) {
        int c_id = data.contour_idx[i];
        if (c_id < 0 || c_id >= data.contours.size()) continue;

        // Group 1: Sub-Updates that process collections of mats
        if (mesh_contour) {
            filtered_contours.push_back(data.contours[c_id]);
        }
        if (mesh_hull_line || mesh_hull_filled) {
            if (i < data.hullP_vec.size()) filtered_hulls.push_back(data.hullP_vec[i]);
        }
        if (mesh_minrect) {
            if (i < data.minRect_vec.size()) filtered_rects.push_back(data.minRect_vec[i]);
        }

        // Group 2: Direct Vertex Injection (Defects)
        const cv::Mat& contour = data.contours[c_id];
        if (!contour.empty() && i < data.defects_vec.size() && (mesh_defect_lines || mesh_defect_dots)) {
            const auto& d_vec = data.defects_vec[i];
            const cv::Point* pts = (const cv::Point*)contour.data;
            int npts = (int)contour.total();

            for (const auto& d : d_vec) {
                float depth = (float)d[3] / 256.f; 
                if (depth < min_depth) continue;

                int start_idx = d[0];
                int end_idx = d[1];
                int far_idx = d[2];

                if (far_idx < npts) {
                    cv::Point p_far = pts[far_idx];

                    if (mesh_defect_dots) {
                        float effective_radius = dot_radius * resize_factor;
                        float rx_ndc = effective_radius / half_w; 
                        float ry_ndc = effective_radius / half_h;
                        glm::vec2 v_far( (p_far.x / (half_w * 2.f)) * 2.f - 1.f, 1.f - (p_far.y / (half_h * 2.f)) * 2.f );
                        mesh_defect_dots->addCircle(v_far, rx_ndc, ry_ndc, 24); 
                    }

                    if (mesh_defect_lines && start_idx < npts && end_idx < npts) {
                        cv::Point p_start = pts[start_idx];
                        cv::Point p_end = pts[end_idx];
                        float effective_width = line_width * resize_factor;
                        
                        mesh_defect_lines->addQuadLine(p_start, p_far, half_w, half_h, effective_width);
                        mesh_defect_lines->addQuadLine(p_far, p_end, half_w, half_h, effective_width);
                    }
                }
            }
        }
    }

    // Dispatch batched subsets to objects that handle their own triangulation internally
    // This maintains zero-copy vectorization for those structures while only doing one filter loop.
    if (mesh_contour) {
        mesh_contour->update(filtered_contours, half_w, half_h, resize_factor, true);
    }
    if (mesh_hull_filled) {
        mesh_hull_filled->update(filtered_hulls, half_w, half_h, resize_factor, true);
    }
    if (mesh_hull_line) {
        mesh_hull_line->update(filtered_hulls, half_w, half_h, resize_factor, true);
    }
    if (mesh_minrect) {
        mesh_minrect->update(filtered_rects, half_w, half_h, resize_factor);
    }
}


