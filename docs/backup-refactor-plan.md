Processor-Owned Analysis
Design Decision
Analysis logic moves to ICVProcessor as protected method:

Processors call base 
analyzeContours()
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
    virtual AnalysisData analyzeContours(cv::UMat threshold, timestamp);
};
Flow
Camera Thread         Analysis Pool        Slow Pool
─────────────         ─────────────        ─────────
processFrame()
  │
  ├─ process()
  │
  └─ analyzeAsync() ▶ clone + analyzeContours()
                       ├─ findContours
                       ├─ hull/defects
                       ├─ callback(data) ◀─ FAST
                       └─ enqueue ──────▶ tracking + Lua
Phases
Add analyzeAsync() and protected 
analyzeContours()
 to ICVProcessor
Move logic from cvglCV::analyzeContours to ICVProcessor::analyzeContours
Implement analyzeAsync() in ProcessorBasic (clone + call base)
Update remaining processors
Update call site in cvgl_lua_MainProcess::processFrame()
ProcessorTextureSynthesis override (small-res)

Comment
⌥⌘M
