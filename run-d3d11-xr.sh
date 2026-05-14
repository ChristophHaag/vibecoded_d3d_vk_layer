#!/bin/bash
# Run a D3D11 OpenXR app on Linux via DXVK + translation layers.
# Usage: ./run-d3d11-xr.sh [app] [args...]
# If no app given, runs the built triangle example.

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
BUILD_DIR="${SCRIPT_DIR}/build"

# Vulkan implicit layer: injects OpenXR-required extensions into DXVK's device
export VK_INSTANCE_LAYERS="${VK_INSTANCE_LAYERS:+$VK_INSTANCE_LAYERS:}VK_LAYER_DXVK_xr_extensions"
export VK_LAYER_PATH="${BUILD_DIR}/vklayer${VK_LAYER_PATH:+:$VK_LAYER_PATH}"

# OpenXR API layer: translates D3D graphics bindings to Vulkan
export XR_ENABLE_API_LAYERS="${XR_ENABLE_API_LAYERS:+$XR_ENABLE_API_LAYERS:}XR_APILAYER_DXVK_d3d_interop"
export XR_API_LAYER_PATH="${BUILD_DIR}/layer${XR_API_LAYER_PATH:+:$XR_API_LAYER_PATH}"

# DXVK WSI
export DXVK_WSI_DRIVER="${DXVK_WSI_DRIVER:-SDL3}"

APP="${1:-${BUILD_DIR}/examples/d3d11_openxr_triangle/d3d11_openxr_triangle}"
shift 2>/dev/null

echo "[run-d3d11-xr] VK_INSTANCE_LAYERS=$VK_INSTANCE_LAYERS"
echo "[run-d3d11-xr] XR_ENABLE_API_LAYERS=$XR_ENABLE_API_LAYERS"
echo "[run-d3d11-xr] Running: $APP $*"

exec "$APP" "$@"
