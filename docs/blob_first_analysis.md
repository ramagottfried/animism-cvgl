# Blob-First Analysis Architecture

Overview document for processor-driven contour extraction and analysis.

## Revised Architecture

```
                     Input Frame
                          │
                          ▼
                   ┌──────────────┐
                   │ ICVProcessor │
                   │  process()   │
                   │  getContours() ← returns contours if available
                   └──────────────┘
                          │
         ┌────────────────┼────────────────┐
         │                │                │
   Basic/Diff/Canny   DenseFlow      ONNX Segment
   (returns empty)   (returns empty)  (contours at 256×256)
         │                │                │
         └────────────────┼────────────────┘
                          │
              cvglCV::analyzeContours()
              if empty → findContours(threshold_img)
                          │
                  vector<Mat> contours
                          │
                          ▼
              ┌────────────────────────┐
              │  Hull, defects, metrics │
              │  Centroid tracking      │
              └────────────────────────┘
                          │
                   AnalysisData
```

## Interface

```cpp
// ICVProcessor - returns empty by default
virtual std::vector<cv::Mat> getContours() const { return {}; }
virtual std::vector<cv::Vec4i> getHierarchy() const { return {}; }
```

## Why Basic Processors Return Empty

Calling findContours in processor::process() was SLOWER due to:

1. **Conversion overhead**: findContours → `vector<vector<Point>>` → `vector<Mat>`
   ```cpp
   for (const auto& pts : contours_pts) {
       m_cached_contours.push_back(cv::Mat(pts));  // Allocation + copy
   }
   ```

2. **Double copy**: getContours() returns by value
   ```cpp
   if (!processor->getContours().empty()) {  // Copy 1 (temporary)
       data.contours = processor->getContours();  // Copy 2
   }
   ```

3. **Per-frame cost**: ~2-3ms overhead on every frame

## When getContours() IS Faster (ONNX)

ProcessorTextureSynthesis CAN benefit from getContours():
- Segmentation at 256×256 (much smaller than 1920×1080)
- findContours on small image = fast
- Scale contours up when returning
- Overhead of conversion is negligible vs. resolution savings

## Shape Metrics

| Metric     | Formula                 | Meaning        |
| ---------- | ----------------------- | -------------- |
| `solidity` | contourArea / hullArea  | 1.0 = convex   |
| `extent`   | contourArea / bboxArea  | Fill ratio     |

## Future Cleanup

- **measureStats**: Move to standalone utility, processors expose `getLayers()`
- **Velocity prediction**: Use `delta_centroid_*` to predict position for tracking
