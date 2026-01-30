
import torch
import torchvision.models as models
import sys

def export_mobilenet_v3(output_path="mobilenet_v3_features.onnx"):
    try:
        print("Loading MobileNetV3 Large...")
        # Load model with default weights
        weights = models.MobileNet_V3_Large_Weights.DEFAULT
        model = models.mobilenet_v3_large(weights=weights)
        
        # Extract only the features (backbone)
        # This removes the pooling and classifier head
        model = model.features
        model.eval()
        
        # Create dummy input (Batch, Channel, Height, Width)
        # MobileNetV3 expects normalized image batches.
        # Standard size is often 224x224, but it's fully convolutional so variable size works.
        dummy_input = torch.randn(1, 3, 256, 256)
        
        print(f"Exporting to {output_path}...")
        torch.onnx.export(
            model,
            dummy_input,
            output_path,
            export_params=True,
            opset_version=12,
            do_constant_folding=True,
            input_names=['input'],
            output_names=['output'],
            dynamic_axes={
                'input': {0: 'batch_size', 2: 'height', 3: 'width'},
                'output': {0: 'batch_size', 2: 'height', 3: 'width'}
            }
        )
        print("Export successful!")
        
    except Exception as e:
        print(f"Error exporting model: {e}")
        sys.exit(1)

if __name__ == "__main__":
    if len(sys.argv) > 1:
        export_mobilenet_v3(sys.argv[1])
    else:
        export_mobilenet_v3()
