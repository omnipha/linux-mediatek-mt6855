#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# Reproducible out-of-tree builder for llama.cpp b10809 arm64 Vulkan backend
# with Vulkan 1.1 KHR feature/property structs and vkWaitSemaphoresKHR fallback
# for MT6855 PowerVR BXM-8-256 (DDK 1.15@6133110, Vulkan 1.1.170).
#
# Installs out of tree under $PREFIX (default: ~/.local/opt/llama-cpp-vulkan-b10809).
# Does NOT touch OpenClaw config or /opt/pvr-ddk-1.15.
#
# Status (#122, 2027-01-01): fixed PowerVR DDK 1.15@6133110 CDM HWR,
# subgroup-128 inactive-lane bug, f16acc drift, and m-tile slowdown via
# vendor-gated Vulkan 1.1 quirks in ggml-vulkan.cpp. Verified 20/20 cosine
# > 0.999 vs matched CPU (fa=off) with dHWR=0, but still 4.4-5.5x slower
# than CPU. Opt-in only; openclaw-gateway.service keeps CPU llama-server.

set -euo pipefail

TAG="b10809"
TARBALL_NAME="llama-${TAG}-bin-ubuntu-vulkan-arm64.tar.gz"
TARBALL_URL="https://github.com/ggml-org/llama.cpp/releases/download/${TAG}/${TARBALL_NAME}"
TARBALL_SHA256="fc6cd3084aea0f63244a8a29231a8499642a0235958619cb80c3eedc0629fbaf"

REPO_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
PATCH="${REPO_ROOT}/tools/mt6855-llama-vulkan/0001-ggml-vulkan-vk11-khr-features.patch"
PREFIX="${PREFIX:-${HOME}/.local/opt/llama-cpp-vulkan-${TAG}}"
SRC_DIR="${SRC_DIR:-${HOME}/.local/src/llama-cpp-${TAG}}"
BUILD_DIR="${BUILD_DIR:-${HOME}/.local/src/llama-cpp-${TAG}-build-vk}"
JOBS="${JOBS:-2}"

[ -f "${PATCH}" ] || { echo "missing patch: ${PATCH}" >&2; exit 1; }
for tool in curl tar sha256sum git cmake ninja c++ glslc; do
    command -v "${tool}" >/dev/null 2>&1 || { echo "missing build tool: ${tool}" >&2; exit 1; }
done

mkdir -p "${PREFIX}" "$(dirname "${SRC_DIR}")"

TARBALL="${PREFIX}/${TARBALL_NAME}"
if [ ! -f "${TARBALL}" ]; then
    curl -fsSL -o "${TARBALL}" "${TARBALL_URL}"
fi
echo "${TARBALL_SHA256}  ${TARBALL}" | sha256sum -c -

if [ ! -x "${PREFIX}/llama-${TAG}/llama-server" ]; then
    tar -xzf "${TARBALL}" -C "${PREFIX}"
fi

if [ ! -d "${SRC_DIR}/.git" ]; then
    git clone --depth 1 --branch "${TAG}" --filter=blob:none --sparse \
        https://github.com/ggml-org/llama.cpp.git "${SRC_DIR}"
    git -C "${SRC_DIR}" sparse-checkout set \
        ggml/src/ggml-vulkan ggml/src/ggml-cpu ggml/include ggml/cmake
fi

if [ ! -f "${SRC_DIR}/ggml/ggml.pc.in" ]; then
    : > "${SRC_DIR}/ggml/ggml.pc.in"
fi

if ! git -C "${SRC_DIR}" apply --reverse --check "${PATCH}" >/dev/null 2>&1; then
    git -C "${SRC_DIR}" apply --check "${PATCH}"
    git -C "${SRC_DIR}" apply "${PATCH}"
fi

cmake -S "${SRC_DIR}/ggml" \
      -B "${BUILD_DIR}" \
      -G Ninja \
      -DCMAKE_BUILD_TYPE=Release \
      -DBUILD_SHARED_LIBS=ON \
      -DGGML_BACKEND_DL=ON \
      -DGGML_VULKAN=ON \
      -DGGML_CPU=OFF \
      -DGGML_NATIVE=OFF \
      -DGGML_OPENMP=ON \
      -DGGML_BUILD_TESTS=OFF \
      -DGGML_BUILD_EXAMPLES=OFF \
      -DCMAKE_CXX_FLAGS_RELEASE="-O2 -DNDEBUG" \
      -DCMAKE_BUILD_RPATH='$ORIGIN'

cmake --build "${BUILD_DIR}" --target ggml-vulkan -j"${JOBS}"

DST="${PREFIX}/llama-${TAG}/libggml-vulkan.so"
if [ -f "${DST}" ] && [ ! -f "${DST}.orig-upstream" ]; then
    cp -a "${DST}" "${DST}.orig-upstream"
fi
cp -a "${BUILD_DIR}/bin/libggml-vulkan.so" "${DST}"
chmod 0755 "${DST}"
echo "Built and staged ${DST}"
sha256sum "${DST}"
