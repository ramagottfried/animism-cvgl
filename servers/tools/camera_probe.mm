#include <iostream>
#include <opencv2/opencv.hpp>
#include <string>
#include <vector>

#import <AVFoundation/AVFoundation.h>

using namespace std;
using namespace cv;

// Helper to get camera names using AVFoundation
std::vector<std::string> getCameraNames()
{
  std::vector<std::string> names;

  @autoreleasepool
  {
    // Prepare discovery session types
    NSMutableArray *deviceTypes = [NSMutableArray arrayWithArray:@[
      AVCaptureDeviceTypeBuiltInWideAngleCamera, AVCaptureDeviceTypeExternalUnknown
    ]];

    // Add Continuity Camera if available (macOS 13.0+)
    if (@available(macOS 13.0, *))
    {
      [deviceTypes addObject:AVCaptureDeviceTypeContinuityCamera];
    }

    AVCaptureDeviceDiscoverySession *discoverySession = [AVCaptureDeviceDiscoverySession
        discoverySessionWithDeviceTypes:deviceTypes
                              mediaType:AVMediaTypeVideo
                               position:AVCaptureDevicePositionUnspecified];

    NSArray<AVCaptureDevice *> *devices = discoverySession.devices;

    for (AVCaptureDevice *device in devices)
    {
      names.push_back(std::string([device.localizedName UTF8String]));
    }
  }

  return names;
}

int main(int argc, char **argv)
{
  cout << "--- CVGL Camera Probe ---" << endl;
  cout << "Scanning for available video capture devices..." << endl;
  cout << "-----------------------------------------------" << endl;

  // 1. Get List of Device Names from OS
  std::vector<std::string> cameraNames = getCameraNames();

  if (cameraNames.empty())
  {
    cout << "(AVFoundation found no devices matching criteria)" << endl;
  }
  else
  {
    cout << "System reported " << cameraNames.size() << " device(s):" << endl;
    for (size_t i = 0; i < cameraNames.size(); ++i)
    {
      cout << "  Device " << i << ": " << cameraNames[i] << endl;
    }
    cout << "-----------------------------------------------" << endl;
  }

  int valid_cameras = 0;

  // Redirect stderr to null to hide OpenCV errors for invalid indices
  freopen("/dev/null", "w", stderr);

  // Scan indices 0 through 9
  for (int i = 0; i < 10; i++)
  {
    VideoCapture cap;
    cap.open(i);

    if (cap.isOpened())
    {
      valid_cameras++;

      double width = cap.get(CAP_PROP_FRAME_WIDTH);
      double height = cap.get(CAP_PROP_FRAME_HEIGHT);
      double fps = cap.get(CAP_PROP_FPS);
      string backend = cap.getBackendName();

      // Print to stdout
      cout << "[Index " << i << "]: AVAILABLE";

      // Try to match with our name list
      if (i < cameraNames.size())
      {
        cout << " (" << cameraNames[i] << ")";
      }
      cout << endl;

      cout << "  Backend:    " << backend << endl;
      cout << "  Resolution: " << width << " x " << height << endl;
      if (fps > 0)
        cout << "  FPS:        " << fps << endl;

      cap.release();
    }
  }

  if (valid_cameras == 0)
  {
    cout << "No cameras found on indices 0-9 using OpenCV." << endl;
  }

  cout << "-----------------------------------------------" << endl;
  return 0;
}
