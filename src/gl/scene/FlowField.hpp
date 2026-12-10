#pragma once

#include "gl/Framebuffer.hpp"
#include "gl/ShaderSpec.hpp"
#include "gl/scene/ScenePlan.hpp"
#include "params/IControllable.hpp"
#include <memory>
#include <opencv2/opencv.hpp>
#include <opencv2/video/tracking.hpp>
#include <vector>

class Shader;

// Optical flow between the last two camera frames it saw, sized by the camera frame: on the GPU
// (hsflow, normal flow) or with OpenCV DIS on the CPU, into one RG16F field in camera texcoords per
// second, which the loop's displace and the motion mask read. Owned by Scene. GL thread, except
// the /gl/flow/ parameters' setters, which are plain values like ShaderSpec::Attributes.
class FlowField
{
public:
  // Once, from Scene::init. spec is the flow ShaderSpec; it must outlive this.
  void init(const ShaderSpec &spec);
  // The /gl/flow/ parameters; none before init.
  std::vector<Parameter> parameters();

  // A new camera frame (BGR, BGRA or single-channel 8-bit) captured at captureSeconds. An empty
  // frame, or one that does not become continuous 8-bit luma, makes flow forget.
  void newCameraFrame(const cv::UMat &frame, double captureSeconds);
  // Frames and field both: a later pair must not span frames flow did not see.
  void forget();
  // The field only: an old field must not move new trails.
  void forgetField();
  // Consumes a pending frame: a field from it and the one before, when both are there and close
  // enough in time. shader is the flow program (DIS does not use it).
  void run(Shader *shader, const scene_plan::RenderInfo &info);
  // The field holds a result written within the last second of scene time.
  bool fresh(const scene_plan::RenderInfo &info) const;

  // The field texture (RG16F, camera texcoords per second); 0 until a frame has allocated it.
  GLuint fieldTexture() const;
  // The field's width over its height; 1 until a frame has sized it.
  float aspect() const;

private:
  const ShaderSpec *m_spec = nullptr;
  std::unique_ptr<ShaderSpec::Attributes> m_attrs; // the /gl/flow/ parameters
  std::unique_ptr<FlowTargets> m_targets;          // made when a frame arrives, sized by it
  cv::Ptr<cv::DISOpticalFlow> m_dis;               // method 2, created on first use
  bool m_pending = false;                          // a frame arrived that run has not consumed
  bool m_field_valid = false;                      // the field holds a result
  double m_field_time = 0.0;                       // scene time the field was written
};
