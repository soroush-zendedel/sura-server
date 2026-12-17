#!/bin/bash

rm -rf build
mkdir build
cd build

cmake .. -DGGML_CUDA=OFF -DGGML_METAL=OFF -DGGML_VULKAN=OFF -DGGML_SYCL=OFF -DGGML_BLAS=OFF -DGGML_BACKEND_DL=OFF
cmake --build . --config Release -j "$(nproc)"
