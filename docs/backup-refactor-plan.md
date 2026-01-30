Processor-Owned Analysis
Design Decision
Analysis logic moves to ICVProcessor as protected method:

Processors call base 
analyzeContour()
 after cloning threshold
Can be overridden per-processor (e.g., ONNX small-res)
Keeps everything in one place
Interface
class ICVProcessor {
public:
    virtual void analyzeAsync(
        ThreadPool& pool,
        timestamp,
        std::function<void(AnalysisData)> onComplete);
protected:
    // Shared analysis - derived classes can override
    virtual AnalysisData analyzeContour(cv::UMat threshold, timestamp);
};
Flow
Camera Thread         Analysis Pool        Slow Pool
─────────────         ─────────────        ─────────
processFrame()
  │
  ├─ process()
  │
  └─ analyzeAsync() ▶ clone + analyzeContour()
                       ├─ findContours
                       ├─ hull/defects
                       ├─ callback(data) ◀─ FAST
                       └─ enqueue ──────▶ tracking + Lua
Phases
Add analyzeAsync() and protected 
analyzeContour()
 to ICVProcessor
Move logic from cvglCV::analyzeContour to ICVProcessor::analyzeContour
Implement analyzeAsync() in ProcessorBasic (clone + call base)
Update remaining processors
Update call site in cvgl_lua_MainProcess::processFrame()
ProcessorTextureSynthesis override (small-res)

Comment
⌥⌘M
