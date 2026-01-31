#!/usr/bin/env python3
"""
Synthetic Blob Tracking Test Video Generator

This script generates a test video with controlled blob movements to test
tracking algorithms. It includes scenarios that commonly cause ID swaps:
- Crossing paths
- Appearing/disappearing blobs
- Varying speeds
- Close proximity

Usage:
    python generate_test_video.py [output_path]

Output:
    tracking_test.mp4 (or specified path)
"""

import cv2
import numpy as np
import math
import argparse

# Video settings
WIDTH = 640
HEIGHT = 480
FPS = 30
DURATION = 10  # seconds
TOTAL_FRAMES = FPS * DURATION

# Blob settings
BLOB_RADIUS = 30
BLOB_COLOR = (255, 255, 255)  # White blobs on black background


class Blob:
    def __init__(self, name, color, start_frame=0, end_frame=TOTAL_FRAMES):
        self.name = name
        self.color = color
        self.start_frame = start_frame
        self.end_frame = end_frame
        self.positions = []  # List of (x, y) for each frame
    
    def is_visible(self, frame):
        return self.start_frame <= frame < self.end_frame
    
    def get_position(self, frame):
        if not self.is_visible(frame):
            return None
        idx = frame - self.start_frame
        if idx < len(self.positions):
            return self.positions[idx]
        return None


def create_test_scenarios():
    """Create blobs with specific movement patterns to test tracking."""
    blobs = []
    
    # === Scenario 1: Two blobs crossing paths (frames 0-90) ===
    # This tests if IDs swap when blobs cross
    blob_a = Blob("A", (0, 0, 255), start_frame=0, end_frame=90)  # Red
    blob_b = Blob("B", (0, 255, 0), start_frame=0, end_frame=90)  # Green
    
    for f in range(90):
        t = f / 90.0
        # Blob A moves left to right, slightly up
        ax = int(50 + t * (WIDTH - 100))
        ay = int(HEIGHT/2 - 50 + t * 30)
        blob_a.positions.append((ax, ay))
        
        # Blob B moves right to left, slightly down
        bx = int(WIDTH - 50 - t * (WIDTH - 100))
        by = int(HEIGHT/2 + 50 - t * 30)
        blob_b.positions.append((bx, by))
    
    blobs.extend([blob_a, blob_b])
    
    # === Scenario 2: Appearing/disappearing blob (frames 90-180) ===
    # This tests noteOn/noteOff events
    blob_c = Blob("C", (255, 255, 0), start_frame=90, end_frame=180)  # Cyan
    blob_d = Blob("D", (255, 0, 255), start_frame=120, end_frame=150)  # Magenta (brief appearance)
    
    for f in range(90):
        t = f / 90.0
        # Blob C orbits center
        cx = int(WIDTH/2 + 100 * math.cos(t * 2 * math.pi))
        cy = int(HEIGHT/2 + 100 * math.sin(t * 2 * math.pi))
        blob_c.positions.append((cx, cy))
    
    for f in range(30):
        # Blob D appears briefly in corner
        blob_d.positions.append((WIDTH - 80, 80))
    
    blobs.extend([blob_c, blob_d])
    
    # === Scenario 3: Three blobs converging and separating (frames 180-270) ===
    # This tests close proximity matching
    blob_e = Blob("E", (128, 0, 255), start_frame=180, end_frame=270)  # Purple
    blob_f = Blob("F", (0, 128, 255), start_frame=180, end_frame=270)  # Orange
    blob_g = Blob("G", (255, 128, 0), start_frame=180, end_frame=270)  # Blue-ish
    
    for f in range(90):
        t = f / 90.0
        # All three converge to center then separate
        if t < 0.5:
            # Converging
            spread = 1.0 - (t * 2)
        else:
            # Separating
            spread = (t - 0.5) * 2
        
        angle_e = 0
        angle_f = 2 * math.pi / 3
        angle_g = 4 * math.pi / 3
        
        dist = 50 + spread * 150
        
        blob_e.positions.append((
            int(WIDTH/2 + dist * math.cos(angle_e)),
            int(HEIGHT/2 + dist * math.sin(angle_e))
        ))
        blob_f.positions.append((
            int(WIDTH/2 + dist * math.cos(angle_f)),
            int(HEIGHT/2 + dist * math.sin(angle_f))
        ))
        blob_g.positions.append((
            int(WIDTH/2 + dist * math.cos(angle_g)),
            int(HEIGHT/2 + dist * math.sin(angle_g))
        ))
    
    blobs.extend([blob_e, blob_f, blob_g])
    
    # === Scenario 4: Fast vs slow blob (frames 270-300) ===
    # Tests velocity-based matching (if implemented)
    blob_h = Blob("H", (0, 255, 255), start_frame=270, end_frame=300)  # Yellow
    blob_i = Blob("I", (255, 200, 200), start_frame=270, end_frame=300)  # Light pink
    
    for f in range(30):
        t = f / 30.0
        # Fast blob
        hx = int(50 + t * (WIDTH - 100))
        hy = int(HEIGHT/3)
        blob_h.positions.append((hx, hy))
        
        # Slow blob
        ix = int(50 + t * (WIDTH - 100) * 0.3)
        iy = int(2 * HEIGHT/3)
        blob_i.positions.append((ix, iy))
    
    blobs.extend([blob_h, blob_i])
    
    return blobs


def generate_video(output_path, show_labels=True):
    """Generate the test video."""
    
    fourcc = cv2.VideoWriter_fourcc(*'mp4v')
    out = cv2.VideoWriter(output_path, fourcc, FPS, (WIDTH, HEIGHT))
    
    blobs = create_test_scenarios()
    
    for frame_num in range(TOTAL_FRAMES):
        # Black background
        frame = np.zeros((HEIGHT, WIDTH, 3), dtype=np.uint8)
        
        # Draw scenario labels
        if frame_num < 90:
            scenario = "Scenario 1: Crossing Paths"
        elif frame_num < 180:
            scenario = "Scenario 2: Appear/Disappear"
        elif frame_num < 270:
            scenario = "Scenario 3: Converge/Separate"
        else:
            scenario = "Scenario 4: Fast vs Slow"
        
        if show_labels: 
            cv2.putText(frame, scenario, (10, 30), 
                        cv2.FONT_HERSHEY_SIMPLEX, 0.7, (100, 100, 100), 2)
            cv2.putText(frame, f"Frame: {frame_num}", (10, HEIGHT - 20),
                        cv2.FONT_HERSHEY_SIMPLEX, 0.5, (100, 100, 100), 1)
        
        # Draw blobs
        for blob in blobs:
            pos = blob.get_position(frame_num)
            if pos:
                # Draw filled circle
                cv2.circle(frame, pos, BLOB_RADIUS, blob.color, -1)
                
                # Draw label if enabled
                if show_labels:
                    label_pos = (pos[0] - 8, pos[1] + 5)
                    cv2.putText(frame, blob.name, label_pos,
                               cv2.FONT_HERSHEY_SIMPLEX, 0.6, (0, 0, 0), 2)
        
        out.write(frame)
    
    out.release()
    print(f"Generated test video: {output_path}")
    print(f"  Resolution: {WIDTH}x{HEIGHT}")
    print(f"  FPS: {FPS}")
    print(f"  Duration: {DURATION}s ({TOTAL_FRAMES} frames)")
    print(f"  Scenarios:")
    print(f"    1. Crossing paths (0-90)")
    print(f"    2. Appear/disappear (90-180)")
    print(f"    3. Converge/separate (180-270)")
    print(f"    4. Fast vs slow (270-300)")


def main():
    parser = argparse.ArgumentParser(description='Generate blob tracking test video')
    parser.add_argument('output', nargs='?', default='tracking_test.mp4',
                       help='Output video path (default: tracking_test.mp4)')
    parser.add_argument('--no-labels', action='store_true',
                       help='Disable blob labels (cleaner for CV input)')
    args = parser.parse_args()
    
    generate_video(args.output, show_labels=not args.no_labels)


if __name__ == '__main__':
    main()
