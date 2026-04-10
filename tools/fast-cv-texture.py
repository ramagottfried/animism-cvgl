import cv2
import time
import numpy as np
from skimage.segmentation import felzenszwalb, find_boundaries
from skimage.color import label2rgb

# --- STARTING PARAMETERS ---
segmentation_scale = 200.0  
segmentation_sigma = 0.5
segmentation_min_size = 50

# How large the matrix is for clustering (Dictates your FPS and polygon node count)
PROCESS_RES = 160  # Sweet spot for responsiveness and detail
DISPLAY_RES = 448

cap = cv2.VideoCapture(0)
if not cap.isOpened():
    print("Error: Could not open camera.")
    exit()

print("\nRunning High-Speed Computer Vision Texture Segmentation!")
print("Press '+' / '-' to change Scale.")
print("Press ']' / '[' to change Min Size.")
print("Press 'q' to quit.")

prev_frame_time = 0
frame_acc = None

while True:
    ret, frame = cap.read()
    if not ret: break

    # Track logic loop speed
    new_frame_time = time.time()
    fps = 1 / (new_frame_time - prev_frame_time) if prev_frame_time > 0 else 0
    prev_frame_time = new_frame_time
    
    # 1. CROP & RESIZE & FORMAT
    # Crop to square to match the neural network frame format you were using
    h, w = frame.shape[:2]
    min_dim = min(h, w)
    cropped_frame = frame[(h-min_dim)//2:(h+min_dim)//2, (w-min_dim)//2:(w+min_dim)//2]
    
    img_small = cv2.resize(cropped_frame, (PROCESS_RES, PROCESS_RES))

    # --- 2. CORE OPTIMIZATION: Bilateral Surface Smoothing ---
    img_smoothed = cv2.bilateralFilter(img_small, d=9, sigmaColor=75, sigmaSpace=75)
    rgb_smoothed = cv2.cvtColor(img_smoothed, cv2.COLOR_BGR2RGB)

    # --- NEW: TEMPORAL STABILIZER (Kills out-of-nowhere flickering) ---
    # Fix the resolution crash: If user presses a hotkey to change resolution live, reset the accumulator!
    if frame_acc is None or frame_acc.shape[:2] != rgb_smoothed.shape[:2]:
        frame_acc = rgb_smoothed.astype(np.float32)
    else:
        # Interpolate heavily with previous frames. Any single frame video noise is instantly crushed.
        cv2.accumulateWeighted(rgb_smoothed, frame_acc, alpha=0.3)
    stable_rgb = cv2.convertScaleAbs(frame_acc)

    # --- ENHANCED: CLEAN CHROMATIC CONTRAST ---
    # Instead of hacking the image with Canny (which spawns thousands of noisy micro-polygons), 
    # we just run a clean, geometric Unsharp filter. This preserves large color blocks 
    # but intensifies the natural borders so they don't bleed.
    blurred_mask = cv2.GaussianBlur(stable_rgb, (0, 0), 3)
    stable_sharp_rgb = cv2.addWeighted(stable_rgb, 1.5, blurred_mask, -0.5, 0)

    # --- 3. NATIVE GRAPH CLUSTERING ALGORITHM ---
    segments = felzenszwalb(stable_sharp_rgb, scale=segmentation_scale, sigma=segmentation_sigma, min_size=segmentation_min_size)

    # --- 4. RAW CONTOUR EXTRACTION (Geometric Smoothing) ---
    boundaries_small = find_boundaries(segments, mode='thick')
    segment_mask_small = (~boundaries_small).astype(np.uint8) * 255
    # Switched to RETR_EXTERNAL. This forcefully kills all secondary "inner" outlines!
    contours_small, _ = cv2.findContours(segment_mask_small, cv2.RETR_EXTERNAL, cv2.CHAIN_APPROX_SIMPLE)
    
    # Scale up mathematical coordinate integers to the exact Display Window dimensions
    scale_factor = DISPLAY_RES / float(PROCESS_RES)
    contours = []
    for c in contours_small:
        # 1. Drop microscopic visual noise contours entirely
        if cv2.contourArea(c) < 5:
            continue
            
        # 2. Mathematically Vectorize the shape!
        # This converts jagged pixel-steps into radically clean, smooth vectors like Illustrator art,
        # massively reducing the complexity/vertex count sent to your synthesizers.
        epsilon = 0.5 * scale_factor  # Tolerance for geometric simplification
        c_smooth = cv2.approxPolyDP(c, epsilon, closed=True)
        
        # 3. Scale up to display dimensions
        c_scaled = c_smooth.astype(np.float32) * scale_factor
        contours.append(c_scaled.astype(np.int32))

    # --- 5. VISUALIZATION COMPOSITING ---
    segments_disp = cv2.resize(segments, (DISPLAY_RES, DISPLAY_RES), interpolation=cv2.INTER_NEAREST)
    frame_disp = cv2.resize(cropped_frame, (DISPLAY_RES, DISPLAY_RES))
    
    frame_disp_rgb = cv2.cvtColor(frame_disp, cv2.COLOR_BGR2RGB)
    
    # Average color fill! Use Bg_label=None so NO segments get forcibly turned solid black.
    segmented_viz_float = label2rgb(segments_disp, frame_disp_rgb, kind='avg', bg_label=None)
    segmented_viz = (segmented_viz_float * 255).astype(np.uint8)
    segmented_viz = cv2.cvtColor(segmented_viz, cv2.COLOR_RGB2BGR)

    # Use native C++ OpenCV routines to trace the thousands of points in array "contours" 
    # over the final visualization in yellow, entirely bypassing python math.
    cv2.polylines(segmented_viz, contours, isClosed=True, color=(0, 255, 255), thickness=1)

    # Build UI HUD
    info_scale = f"Scale: {segmentation_scale:.0f} (+/-)"
    info_min = f"Min Size: {segmentation_min_size:.0f} (]/[)"
    info_res = f"Proccess Res: {PROCESS_RES}px (</>)"
    cv2.putText(frame_disp, info_scale, (10, 30), cv2.FONT_HERSHEY_SIMPLEX, 0.7, (0, 255, 0), 2)
    cv2.putText(frame_disp, info_min, (10, 60), cv2.FONT_HERSHEY_SIMPLEX, 0.7, (0, 255, 0), 2)
    cv2.putText(frame_disp, info_res, (10, 90), cv2.FONT_HERSHEY_SIMPLEX, 0.7, (0, 255, 0), 2)
    cv2.putText(frame_disp, f"Total Segments: {len(contours)}", (10, 120), cv2.FONT_HERSHEY_SIMPLEX, 0.7, (0, 255, 0), 2)
    cv2.putText(frame_disp, f"FPS: {int(fps)}", (10, 150), cv2.FONT_HERSHEY_SIMPLEX, 0.7, (0, 255, 0), 2)

    cv2.imshow('Raw Camera Feed', frame_disp)
    cv2.imshow('Pure CV Texture Segments', segmented_viz)

    # Hotkey Inputs
    # Yield 20ms to OS UI event pump so keypresses successfully register on heavy workloads
    key = cv2.waitKey(20)
    if key & 0xFF == ord('q'):
        break
    elif key & 0xFF == ord('+') or key & 0xFF == ord('='):
        segmentation_scale += 10
    elif key & 0xFF == ord('-'):
        segmentation_scale = max(10, segmentation_scale - 10)
    elif key & 0xFF == ord(']'):
        segmentation_min_size += 5
    elif key & 0xFF == ord('['):
        segmentation_min_size = max(1, segmentation_min_size - 5)
    elif key & 0xFF == ord('.') or key & 0xFF == ord('>'):
        PROCESS_RES += 32
    elif key & 0xFF == ord(',') or key & 0xFF == ord('<'):
        PROCESS_RES = max(32, PROCESS_RES - 32)

cap.release()
cv2.destroyAllWindows()
