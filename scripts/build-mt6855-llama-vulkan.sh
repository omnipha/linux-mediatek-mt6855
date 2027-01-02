#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# Reproducible out-of-tree builder for llama.cpp b10809 arm64 Vulkan backend
# with Vulkan 1.1 KHR feature/property structs and vkWaitSemaphoresKHR fallback
# for MT6855 PowerVR BXM-8-256 (DDK 1.15@6133110, Vulkan 1.1.170).
#
# Installs out of tree under $PREFIX (default: ~/.local/opt/llama-cpp-vulkan-b10809).
# Does NOT touch OpenClaw config or /opt/pvr-ddk-1.15.
#
# Status (#122, 2027-01-02): fixed PowerVR DDK 1.15@6133110 CDM HWR,
# subgroup-128 inactive-lane bug, f16acc drift, and m-tile slowdown via
# vendor-gated Vulkan 1.1 quirks (0001), then profiled per-op costs and
# switched Q8_0 (64x32 s / 64x64 m) and F32/F16 attention (32x32 s) matmuls
# from BK=32 to BK=8, routed ne11>=2 away from mul_mat_vec, and guarded
# GGML_VK_PERF_LOGGER on compute timestamp support (0002). Verified 20/20
# cosine > 0.999 vs CPU (fa=off) with dHWR=0; 1.61-5.46x faster than prior
# Vulkan build, still 1.38-1.47x slower than 4-core CPU at 302-492 tokens
# (3.26x median on short 12-25 tok strings). Opt-in only; openclaw-gateway.service
# keeps CPU llama-server.

set -euo pipefail

TAG="b10809"
TARBALL_NAME="llama-${TAG}-bin-ubuntu-vulkan-arm64.tar.gz"
TARBALL_URL="https://github.com/ggml-org/llama.cpp/releases/download/${TAG}/${TARBALL_NAME}"
TARBALL_SHA256="fc6cd3084aea0f63244a8a29231a8499642a0235958619cb80c3eedc0629fbaf"

REPO_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
PATCH="${REPO_ROOT}/tools/mt6855-llama-vulkan/0001-ggml-vulkan-vk11-khr-features.patch"
PATCH2="${REPO_ROOT}/tools/mt6855-llama-vulkan/0002-ggml-vulkan-pvr-bk8-matmul.patch"
PREFIX="${PREFIX:-${HOME}/.local/opt/llama-cpp-vulkan-${TAG}}"
SRC_DIR="${SRC_DIR:-${HOME}/.local/src/llama-cpp-${TAG}}"
BUILD_DIR="${BUILD_DIR:-${HOME}/.local/src/llama-cpp-${TAG}-build-vk}"
JOBS="${JOBS:-2}"

[ -f "${PATCH}" ] || { echo "missing patch: ${PATCH}" >&2; exit 1; }
[ -f "${PATCH2}" ] || { echo "missing patch: ${PATCH2}" >&2; exit 1; }
for tool in curl tar sha256sum git cmake ninja c++ glslc python3; do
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

if ! git -C "${SRC_DIR}" apply --reverse --check "${PATCH2}" >/dev/null 2>&1; then
    if ! git -C "${SRC_DIR}" apply --reverse --check "${PATCH}" >/dev/null 2>&1; then
        git -C "${SRC_DIR}" apply --check "${PATCH}"
        git -C "${SRC_DIR}" apply "${PATCH}"
    fi
    git -C "${SRC_DIR}" apply --check "${PATCH2}"
    git -C "${SRC_DIR}" apply "${PATCH2}"
fi

# Generate BK=8 F32/F16 matmul SPIR-V from upstream mul_mm.comp without
# modifying mul_mm.comp (avoids regenerating the full 128 MiB shader bundle).
VK_SRC_DIR="${SRC_DIR}/ggml/src/ggml-vulkan"
SH_DIR="${VK_SRC_DIR}/vulkan-shaders"
SPV_TMP="$(mktemp -d "${TMPDIR:-/tmp}/pvr-f32-bk8.XXXXXX")"
trap 'rm -rf "${SPV_TMP}"' EXIT
python3 - "${SH_DIR}/mul_mm.comp" "${SPV_TMP}/mm_f32_bk8.comp" << 'PY'
import sys
src = open(sys.argv[1], "r", encoding="utf-8").read()
old = "#define BK 32\n#define BK_STEP 4"
if src.count(old) != 1:
    raise SystemExit(f"expected 1 match for BK=32 define in mul_mm.comp, got {src.count(old)}")
open(sys.argv[2], "w", encoding="utf-8").write(src.replace(old, "#define BK 8\n#define BK_STEP 4", 1))
PY
COMMON_FLAGS=(
    "-I${SH_DIR}"
    -DDATA_A_F32=1 -DLOAD_VEC_A=4 -DLOAD_VEC_B=4 -DD_TYPE=float
    -DFLOAT16=1 -DFLOAT_TYPE=float16_t -DFLOAT_TYPEV2=f16vec2
    -DFLOAT_TYPEV4=f16vec4 -DFLOAT_TYPEV8=f16mat2x4
    -DACC_TYPE=float -DACC_TYPEV2=vec2 -DACC_TYPEV4=vec4
    -DACC_TYPE_MAX=3.402823466e+38 -DA_TYPE=vec4
)
glslc --target-env=vulkan1.1 -O "${COMMON_FLAGS[@]}" \
    -DB_TYPE=vec4 -DB_TYPE_SCALAR=float -DB_TYPEV4=vec4 -DB_TYPE_F32=1 \
    "${SPV_TMP}/mm_f32_bk8.comp" -o "${SPV_TMP}/mm_f32_f32_bk8.spv"
glslc --target-env=vulkan1.1 -O "${COMMON_FLAGS[@]}" \
    -DB_TYPE=f16vec4 -DB_TYPE_SCALAR=float16_t -DB_TYPEV4=f16vec4 \
    "${SPV_TMP}/mm_f32_bk8.comp" -o "${SPV_TMP}/mm_f32_f16_bk8.spv"
python3 - "${VK_SRC_DIR}/pvr_f32_bk8_spv.inc" \
    "pvr_matmul_f32_f32_bk8" "${SPV_TMP}/mm_f32_f32_bk8.spv" \
    "pvr_matmul_f32_f16_bk8" "${SPV_TMP}/mm_f32_f16_bk8.spv" << 'PY'
import sys
with open(sys.argv[1], "w", encoding="utf-8") as out:
    out.write("// Generated from vulkan-shaders/mul_mm.comp with BK=8 for PowerVR Vulkan 1.1\n")
    for i in range(2, len(sys.argv), 2):
        name, spv = sys.argv[i], sys.argv[i + 1]
        data = open(spv, "rb").read()
        out.write(f"static const unsigned char {name}_data[] = {{\n")
        for off in range(0, len(data), 16):
            out.write("    " + ", ".join(f"0x{b:02x}" for b in data[off:off+16]) + ",\n")
        out.write(f"}};\nstatic const size_t {name}_len = sizeof({name}_data);\n\n")
PY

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
