#!/bin/bash
set -e

# Usage:
#   ./build.sh breakout              # Native train/eval -> ./puffer
#   ./build.sh breakout mybin        # Native -> ./mybin (does not clobber ./puffer)
#   ./build.sh breakout --cu         # GPU environment (CUDA, or Metal with --metal)
#   ./build.sh robot_arm             # CUDA-only; implies --cu
#   ./build.sh breakout --float      # float32 precision (required for --slowly)
#   ./build.sh breakout --metal      # Metal training executable (Apple Silicon)
#   ./build.sh breakout --cpu        # Play/eval binary (optimized) -> ./ENV
#   ./build.sh osrs_inferno --cpu     # OSRS visual policy viewer -> ./osrs_inferno
#   ./build.sh nethack --cpu          # NetHack TTY demo (ocean/nethack/nethack.c)
#   ./build.sh breakout myplay --cpu # Play -> ./myplay
#   ./build.sh breakout --debug      # Debug (-O0 -g; sanitizers on --cpu)
#   ./build.sh breakout --web        # Emscripten web build
#                                    # packs website 1M-cap policy + *_web.ini
#                                    # copy build/web/ENV/* to ../docker/puffer.ai/docs/assets/ENV/
#   ./build.sh breakout --profile    # Kernel profiling binary
#   ./build.sh constellation         # Sweep dashboard -> ./seethestars
#   ./build.sh cache_data            # Sweep log cache -> ./cache_data
#   ./build.sh trailer               # 5.0 trailer -> ./resources/trailer/trailer (also exports diagrams)
#
# Env is compiled in. Run: ./puffer train|eval|match|sweep [--section.key=value ...]

if [ -z "$1" ]; then
    echo "Usage: ./build.sh ENV [OUT] [--cu] [--arch=sm_XX[,sm_YY[+ptx]]] [--float] [--debug] [--cpu] [--metal] [--web] [--profile] [--rebuild]"
    exit 1
fi
ENV=$1
shift
OUT=""
if [ $# -gt 0 ] && [[ "$1" != -* ]]; then
    OUT=$1
    shift
fi

USE_GPU_ENV=0
SNAKE_RAW=0
FORCE_REBUILD=${PUFFER_FORCE_REBUILD:-0}
while [ $# -gt 0 ]; do
    case $1 in
        --cu) USE_GPU_ENV=1 ;;
        --arch=*) NVCC_ARCH="${1#--arch=}" ;;
        --arch) shift; NVCC_ARCH="$1" ;;
        --float) PRECISION="-DPRECISION_FLOAT" ;;
        --no-onehot) SNAKE_RAW=1 ;;
        --debug) DEBUG=1 ;;
        --web)   MODE=web ;;
        --profile) MODE=profile ;;
        --cpu)   MODE=cpu ;;
        --metal) MODE=metal ;;
        --rebuild) FORCE_REBUILD=1 ;;
        *) echo "Error: unknown argument '$1'" && exit 1 ;;
    esac
    shift
done

if [ "$ENV" = "robot_arm" ]; then
    USE_GPU_ENV=1
    case "${MODE:-native}" in
        cpu|web)
            echo "Error: robot_arm physics is CUDA-only; use the native trainer build" >&2
            exit 1
            ;;
    esac
fi

if [ "$ENV" = "all" ]; then
    FAILED=""
    for env_dir in ocean/*/; do
        env=$(basename "$env_dir")
        if bash "$0" "$env" && bash "$0" "$env" --float; then
            echo "OK: $env"
        else
            echo "FAIL: $env"
            FAILED="$FAILED\n  $env"
        fi
    done

    if [ -n "$FAILED" ]; then
        echo -e "\nFailed builds:$FAILED"
    fi
    exit 0
fi

# Linux/mac
PLATFORM="$(uname -s)"
if [ "$PLATFORM" = "Linux" ]; then
    RAYLIB_NAME='raylib-5.5_linux_amd64'
    OMP_FLAGS=(-fopenmp)
    if [ -f /usr/lib/x86_64-linux-gnu/libomp5.so ] || ldconfig -p 2>/dev/null | grep -q 'libomp5\.so'; then
        OMP_LIB=-lomp5
    else
        OMP_LIB=-lgomp
    fi
    SANITIZE_FLAGS=(-fsanitize=address,undefined,bounds,pointer-overflow -fno-omit-frame-pointer)
    STANDALONE_LDFLAGS=(-lGL)
else
    RAYLIB_NAME='raylib-5.5_macos'
    OMP_PREFIX="$(brew --prefix libomp)"
    OMP_FLAGS=(-Xclang -fopenmp -I"$OMP_PREFIX/include" -L"$OMP_PREFIX/lib" -lomp)
    OMP_LIB=-lomp
    SANITIZE_FLAGS=()
    STANDALONE_LDFLAGS=(-framework Cocoa -framework IOKit -framework CoreVideo -framework OpenGL)
fi

CLANG_WARN=(
    -Wall
    -Wno-narrowing
    -Wno-unreachable-code
    -ferror-limit=3
    -Werror=incompatible-pointer-types
    -Werror=return-type
    -Wno-error=incompatible-pointer-types-discards-qualifiers
    -Wno-incompatible-pointer-types-discards-qualifiers
    -Wno-error=array-parameter
)

download() {
    local name=$1 url=$2
    [ -d "$name" ] && return
    echo "Downloading $name..."
    case "$url" in
        *.zip) curl -sL "$url" -o "$name.zip" && unzip -q "$name.zip" && rm "$name.zip" ;;
        *)     curl -sL "$url" -o "$name.tar.gz" && tar xf "$name.tar.gz" && rm "$name.tar.gz" ;;
    esac
}

RAYLIB_URL="https://github.com/raysan5/raylib/releases/download/5.5"
if [ "$MODE" = "web" ]; then
    RAYLIB_NAME='raylib-5.5_webassembly'
    download "$RAYLIB_NAME" "$RAYLIB_URL/$RAYLIB_NAME.zip"
else
    download "$RAYLIB_NAME" "$RAYLIB_URL/$RAYLIB_NAME.tar.gz"
fi

RAYLIB_A="$RAYLIB_NAME/lib/libraylib.a"
INCLUDES=(-I./$RAYLIB_NAME/include -I./src -I./vendor)
LINK_ARCHIVES=("$RAYLIB_A")
EXTRA_SRC=""
EXTRA_LDFLAGS=()
EXTRA_CFLAGS=()
if [ -n "${NVCC_EXTRA:-}" ]; then
    read -ra _nvcc_extra <<< "$NVCC_EXTRA"
    EXTRA_CFLAGS+=("${_nvcc_extra[@]}")
fi
SRC_FILE=""

if [ "$ENV" = "clifford" ]; then
    EXTRA_CFLAGS+=(-DCLIFFORD_USE_SHORTCUT_GATES="${CLIFFORD_USE_SHORTCUT_GATES:-0}")
    EXTRA_CFLAGS+=(-DCLIFFORD_PAIR_ONEHOT="${CLIFFORD_PAIR_ONEHOT:-0}")
    if [ -n "${CLIFFORD_N_QUBITS:-}" ]; then
        EXTRA_CFLAGS+=(-DCLIFFORD_N_QUBITS="$CLIFFORD_N_QUBITS")
    fi
fi

if [ "$ENV" = "constellation" ]; then
    SRC_DIR="src"
    OUTPUT_NAME="seethestars"
    STANDALONE=1
    CLANG_WARN+=(-Wno-unused-function)
elif [ "$ENV" = "cache_data" ]; then
    SRC_DIR="src"
    OUTPUT_NAME="cache_data"
    SRC_FILE="src/constellation.c"
    EXTRA_CFLAGS+=(-DPUFFER_CACHE_DATA)
    STANDALONE=1
    CLANG_WARN+=(-Wno-unused-function)
elif [ "$ENV" = "trailer" ]; then
    SRC_DIR="resources/trailer"
    OUTPUT_NAME="resources/trailer/trailer"
    SRC_FILE="resources/trailer/puffer5.c"
    EXTRA_SRC="resources/trailer/architecture.c resources/trailer/stars.c resources/trailer/plot_scale.c resources/trailer/fonts.c"
    EXTRA_CFLAGS+=(-DARCHITECTURE_LIB -Iresources)
    STANDALONE=1
    CLANG_WARN+=(-Wno-unused-function)
elif [ "$ENV" = "impulse_wars" ]; then
    SRC_DIR="ocean/$ENV"
    if [ "$MODE" = "web" ]; then BOX2D_NAME='box2d-web'
    elif [ "$PLATFORM" = "Linux" ]; then BOX2D_NAME='box2d-linux-amd64'
    else BOX2D_NAME='box2d-macos-arm64'
    fi
    BOX2D_URL="https://github.com/capnspacehook/box2d/releases/latest/download"
    download "$BOX2D_NAME" "$BOX2D_URL/$BOX2D_NAME.tar.gz"
    INCLUDES+=(-I./$BOX2D_NAME/include -I./$BOX2D_NAME/src -I./ocean/impulse_wars -I./vendor/collections-c)
    LINK_ARCHIVES+=("./$BOX2D_NAME/libbox2d.a")
    # C++ trainer only: game is C (void*/compound literals), not C++17.
    if [ -z "${MODE:-}" ] || [ "$MODE" = "native" ] || [ "$MODE" = "profile" ]; then
        EXTRA_SRC="ocean/impulse_wars/impulse_wars_api.c"
    fi
elif [ "$ENV" = "nethack" ]; then
    SRC_DIR="ocean/$ENV"
    EXTRA_CFLAGS+=(-DPUFFER_NETHACK)
    NLE_DIR="vendor/fast-nle"
    NLE_REPO="https://github.com/FinlaySanders/fast-nle.git"
    if [ ! -d "$NLE_DIR/src" ]; then
        echo "Cloning fast-nle from $NLE_REPO ..."
        git clone --depth 1 "$NLE_REPO" "$NLE_DIR"
    fi
    NETHACK_LIB_DIR="$(pwd)/$NLE_DIR/build"
    if [ ! -f "$NETHACK_LIB_DIR/libnethack.so" ]; then
        echo "Building libnethack.so ..."
        NLE_CMAKE_ARGS=()
        if [ "$PLATFORM" = "Darwin" ]; then
            NLE_CMAKE_ARGS+=("-DCMAKE_PROJECT_INCLUDE=$(pwd)/src/fast_nle_compat.cmake")
        fi
        cmake -S "$NLE_DIR" -B "$NETHACK_LIB_DIR" -DCMAKE_BUILD_TYPE=Release "${NLE_CMAKE_ARGS[@]}"
        cmake --build "$NETHACK_LIB_DIR" --target nethack -j"$(getconf _NPROCESSORS_ONLN)"
    fi
    INCLUDES+=(-I./$NLE_DIR/include
               -I./$NLE_DIR/build/_deps/deboost_context-src/include)
    EXTRA_LDFLAGS+=(-L"$NETHACK_LIB_DIR" -lnethack
                    -Xlinker -rpath -Xlinker "$NETHACK_LIB_DIR" -ldl)
elif [ -d "ocean/$ENV" ]; then
    SRC_DIR="ocean/$ENV"
else
    echo "Error: environment '$ENV' not found" && exit 1
fi

# src/ocean.cu compiles only this env's custom net (PUFFER_NETHACK, PUFFER_NMMO3, …).
ENV_UPPER=$(printf '%s' "$ENV" | tr '[:lower:]' '[:upper:]')
EXTRA_CFLAGS+=(-DPUFFER_"$ENV_UPPER")

case "$ENV" in
    osrs_*)
        python3 ocean/osrs/scripts/osrs_asset_manifest.py generate-c-header \
            ocean/osrs/asset_manifest.json \
            --output ocean/osrs/osrs_assets_generated.h
        bash ocean/osrs/scripts/setup-data.sh
        ;;
esac

USER_OUTPUT_NAME=${OUTPUT_NAME-}
OUTPUT_NAME=${OUTPUT_NAME:-$ENV}
if [ -n "$OUT" ]; then
    OUTPUT_NAME=$OUT
fi
# Header-only envs compile src/puffercpu.c. SRC_FILE is the custom standalone
# for osrs_* (visual sim) and nethack (TTY demo); see --cpu / web.sh.
SRC_FILE=${SRC_FILE:-$SRC_DIR/$ENV.c}

if [ "$(uname -m)" = "x86_64" ]; then
    SIMD_FLAGS=(-mavx2 -mfma)
else
    SIMD_FLAGS=()
fi
if [ -n "$DEBUG" ] || [ "$MODE" = "local" ]; then
    CLANG_OPT=(-g -O0 "${CLANG_WARN[@]}" "${SANITIZE_FLAGS[@]}" "${SIMD_FLAGS[@]}")
    NVCC_OPT="-O0 -g"
    LINK_OPT="-g"
else
# No -DNDEBUG: keep assert() active (train/sweep fail-fast with messages).
    CLANG_OPT=(-O2 "${CLANG_WARN[@]}" "${SIMD_FLAGS[@]}")
    NVCC_OPT="-O2 --threads 0"
    LINK_OPT="-O2"
fi
# Dashboard / cache / trailer: compile SRC_FILE only (not puffercpu / CUDA / obs_t).
if [ "$STANDALONE" = "1" ]; then
    if [ "$MODE" = "web" ] || [ "$MODE" = "profile" ]; then
        echo "Error: $ENV is a standalone app, not an env" >&2
        exit 1
    fi
    echo "Compiling $ENV..."
    ${CC:-clang} "${CLANG_OPT[@]}" \
        -I. "${INCLUDES[@]}" \
        "$SRC_FILE" $EXTRA_SRC -o "$OUTPUT_NAME" \
        "${LINK_ARCHIVES[@]}" \
        "${EXTRA_LDFLAGS[@]}" \
        "${STANDALONE_LDFLAGS[@]}" \
        -lm -lpthread \
        -DPLATFORM_DESKTOP \
        "${EXTRA_CFLAGS[@]}"
    echo "Built: ./$OUTPUT_NAME"
    if [ "$ENV" = "trailer" ]; then
        echo "Compiling architecture..."
        ${CC:-clang} "${CLANG_OPT[@]}" \
            -I. "${INCLUDES[@]}" \
            resources/trailer/architecture.c resources/trailer/fonts.c -o resources/trailer/architecture \
            "${LINK_ARCHIVES[@]}" \
            "${EXTRA_LDFLAGS[@]}" \
            "${STANDALONE_LDFLAGS[@]}" \
            -lm -lpthread \
            -DPLATFORM_DESKTOP \
            -Iresources
        echo "Built: ./resources/trailer/architecture"
        echo "Exporting diagrams..."
        mkdir -p resources/trailer/shots
        ./resources/trailer/architecture --shot resources/trailer/shots/loop.png
        ./"$OUTPUT_NAME" --plot resources/trailer/shots/fig_scale.png
    fi
    exit 0
fi
if [ "$MODE" = "cpu" ]; then
    STANDALONE_SOURCE="src/puffercpu.c"
    STANDALONE_DEFINES=()
    case "$ENV" in
        osrs_*|nethack)
            STANDALONE_SOURCE="$SRC_FILE"
            ;;
        *)
            ENV_HEADER="$SRC_DIR/$ENV.h"
            if ! grep -q 'typedef[[:space:]].*obs_t' "$ENV_HEADER" 2>/dev/null; then
                echo "Error: $ENV_HEADER must typedef obs_t for standalone eval"
                exit 1
            fi
            STANDALONE_DEFINES=(
                -DPUFFERCPU_EVAL_MAIN
                -DENV_HEADER=\"$ENV_HEADER\"
                -DPUFFER_ENV_NAME=\"$ENV\"
            )
            ;;
    esac
    FLAGS=(
        -I. -Isrc -I$SRC_DIR -Ivendor "${INCLUDES[@]}"
        "$STANDALONE_SOURCE" $EXTRA_SRC -o "$OUTPUT_NAME"
        "${LINK_ARCHIVES[@]}"
        "${EXTRA_LDFLAGS[@]}"
        "${STANDALONE_LDFLAGS[@]}"
        -lm -lpthread "${OMP_FLAGS[@]}"
        -DPLATFORM_DESKTOP
        "${STANDALONE_DEFINES[@]}"
        "${EXTRA_CFLAGS[@]}"
    )
    echo "Compiling $ENV..."
    ${CC:-clang} "${CLANG_OPT[@]}" "${FLAGS[@]}"
    echo "Built: ./$OUTPUT_NAME"
    exit 0
elif [ "$MODE" = "web" ]; then
    if [ -f "$SRC_DIR/web.sh" ]; then
        source "$SRC_DIR/web.sh"
        exit 0
    fi
    ENV_HEADER="$SRC_DIR/$ENV.h"
    if ! grep -q 'typedef[[:space:]].*obs_t' "$ENV_HEADER" 2>/dev/null; then
        echo "Error: $ENV_HEADER must typedef obs_t for web eval"
        exit 1
    fi
    mkdir -p "build/web/$ENV"
    WEBSITE_DIR="${PUFFER_WEBSITE_DIR:-../docker/puffer.ai}"
    PRELOAD_ENV=()
    if [ "$ENV" = "boxoban" ]; then
        # Do not pack generated boxoban_maps_*.bin or levels/ (hundreds of MB).
        PRELOAD_ENV=(
            --preload-file resources/boxoban/web_maps.bin@resources/boxoban/web_maps.bin
            --preload-file resources/boxoban/Wall_Black.jpg@resources/boxoban/Wall_Black.jpg
            --preload-file resources/boxoban/Crate_Black.jpg@resources/boxoban/Crate_Black.jpg
            --preload-file resources/boxoban/EndPoint_Black.jpg@resources/boxoban/EndPoint_Black.jpg
            --preload-file resources/boxoban/EndPoint_Blue.jpg@resources/boxoban/EndPoint_Blue.jpg
            --preload-file resources/boxoban/GroundGravel_Concrete.jpg@resources/boxoban/GroundGravel_Concrete.jpg
        )
    elif [ -d "resources/$ENV" ]; then
        # Env assets only. Policy weights live in the website repo.
        while IFS= read -r -d '' f; do
            rel="${f#resources/$ENV/}"
            case "$rel" in
                *weights*.bin|*_weights.bin) continue ;;
            esac
            PRELOAD_ENV+=(--preload-file "$f@resources/$ENV/$rel")
        done < <(find "resources/$ENV" -type f -print0)
    fi
    echo "Compiling $ENV for web..."
    PRELOAD=(
        --preload-file resources/shared@resources/shared
        --preload-file config/default.ini@config/default.ini
    )
    if [ -d "ocean/$ENV/generated" ]; then
        PRELOAD+=(--preload-file "ocean/$ENV/generated@ocean/$ENV/generated")
    fi
    if [ -f "config/$ENV.ini" ]; then
        PRELOAD+=(--preload-file "config/$ENV.ini@config/$ENV.ini")
    fi
    # Web overlays + 1M-cap policies live in the website repo.
    SITE_WEB_INI="$WEBSITE_DIR/config/${ENV}_web.ini"
    if [ -f "$SITE_WEB_INI" ]; then
        PRELOAD+=(--preload-file "$SITE_WEB_INI@config/${ENV}_web.ini")
    fi
    SITE_MODELS="$WEBSITE_DIR/docs/assets/models"
    if [ -f "$SITE_MODELS/${ENV}_web_weights.bin" ]; then
        PRELOAD+=(--preload-file "$SITE_MODELS/${ENV}_web_weights.bin@resources/$ENV/${ENV}_web_weights.bin")
        PRELOAD+=(--preload-file "$SITE_MODELS/${ENV}_web_weights.bin@resources/$ENV/${ENV}_weights.bin")
    elif [ -f "$SITE_MODELS/${ENV}_weights.bin" ]; then
        PRELOAD+=(--preload-file "$SITE_MODELS/${ENV}_weights.bin@resources/$ENV/${ENV}_weights.bin")
    fi
    emcc \
        -o "build/web/$ENV/game.html" \
        src/puffercpu.c $EXTRA_SRC \
        -O3 -Wall -Wno-narrowing -Wno-unreachable-code \
        "${LINK_ARCHIVES[@]}" \
        -I. -Isrc -I$SRC_DIR -Ivendor "${INCLUDES[@]}" \
        -L. -L./$RAYLIB_NAME/lib \
        -sASSERTIONS=2 -gsource-map \
        -sUSE_GLFW=3 -sUSE_WEBGL2=1 -sASYNCIFY -sFILESYSTEM -sFORCE_FILESYSTEM=1 \
        --js-library vendor/puf_web_vsync.js \
        --shell-file vendor/minshell.html \
        -sINITIAL_MEMORY=512MB -sALLOW_MEMORY_GROWTH -sSTACK_SIZE=512KB \
        -DPLATFORM_WEB -DGRAPHICS_API_OPENGL_ES3 \
        -DPUFFERCPU_EVAL_MAIN \
        -DENV_HEADER=\"$ENV_HEADER\" \
        -DPUFFER_ENV_NAME=\"$ENV\" \
        --preload-file resources/shared@resources/shared \
        "${PRELOAD_ENV[@]}" \
        "${PRELOAD[@]}" \
        "${EXTRA_CFLAGS[@]}"
    echo "Built: build/web/$ENV/game.html"
    WEBSITE_ASSETS="$WEBSITE_DIR/docs/assets"
    if [ -d "$WEBSITE_ASSETS" ]; then
        mkdir -p "$WEBSITE_ASSETS/$ENV"
        cp -a "build/web/$ENV/." "$WEBSITE_ASSETS/$ENV/"
        echo "Published: $WEBSITE_ASSETS/$ENV/"
    fi
    exit 0
elif [ "$MODE" = "cpu" ]; then
    ENV_HEADER="$SRC_DIR/$ENV.h"
    if ! grep -q 'typedef[[:space:]].*obs_t' "$ENV_HEADER" 2>/dev/null; then
        echo "Error: $ENV_HEADER must typedef obs_t for standalone eval"
        exit 1
    fi

    mkdir -p build
    echo "Compiling standalone CPU eval for $ENV..."
    ${CC:-clang} "${CLANG_OPT[@]}" \
        -I. -Isrc -I$SRC_DIR -Ivendor "${INCLUDES[@]}" \
        -DPLATFORM_DESKTOP \
        -DPUFFERCPU_EVAL_MAIN \
        -DENV_HEADER=\"$ENV_HEADER\" \
        -DPUFFER_ENV_NAME=\"$ENV\" \
        -x c src/puffercpu.h -x none $EXTRA_SRC \
        "${LINK_ARCHIVES[@]}" \
        "${EXTRA_LDFLAGS[@]}" \
        "${STANDALONE_LDFLAGS[@]}" \
        -lm -lpthread "${OMP_FLAGS[@]}" \
        -o "build/cpu_${ENV}"
    echo "Built: ./build/cpu_${ENV}"
    exit 0
fi

if [ "$MODE" = "metal" ]; then
    if [ "$PLATFORM" != "Darwin" ] || [ "$(uname -m)" != "arm64" ]; then
        echo "Error: Metal training requires macOS on Apple Silicon" >&2
        exit 1
    fi
    METAL_ENV_SRC=()
    if [ "$USE_GPU_ENV" = "1" ]; then
        case "$ENV" in
            breakout|admiral|brotato)
                METAL_ENV_SRC=("$SRC_DIR/${ENV}_metal.mm")
                EXTRA_CFLAGS+=(-D"METAL_GPU_$ENV_UPPER")
                ;;
            *)
                echo "Error: no Metal GPU environment implementation for $ENV" >&2
                exit 1
                ;;
        esac
    fi
    if [ "$ENV" = "nethack" ]; then
        METAL_ENV_SRC+=(src/metal_nethack.mm)
    fi
    if [ "$ENV" = "brotato" ]; then
        EXTRA_CFLAGS+=(-ffp-contract=off)
    fi
    ENV_HEADER="$SRC_DIR/$ENV.h"
    TRAIN_BIN="${OUT:-puffer}"
    mkdir -p build
    echo "Compiling $ENV_HEADER -> $TRAIN_BIN (Metal)..."
    ${CXX:-clang++} -std=c++17 -fobjc-arc "${CLANG_OPT[@]}" \
        -I. -Isrc -I"$SRC_DIR" -Ivendor "${INCLUDES[@]}" \
        -DPLATFORM_DESKTOP -DWITH_METAL \
        -DENV_HEADER=\"$ENV_HEADER\" -DPUFFER_ENV_NAME=\"$ENV\" \
        "${EXTRA_CFLAGS[@]}" \
        src/metal_trainer.mm src/metal_platform.mm \
        src/metal_asteroids.mm src/metal_craftax.mm \
        src/metal_minimal.mm src/metal_nmmo3.mm src/metal_osrs.mm \
        src/metal_protein.mm "${METAL_ENV_SRC[@]}" $EXTRA_SRC \
        "${LINK_ARCHIVES[@]}" "${EXTRA_LDFLAGS[@]}" \
        "${OMP_FLAGS[@]}" \
        -framework Metal -framework Foundation -framework QuartzCore \
        -framework Accelerate "${STANDALONE_LDFLAGS[@]}" \
        -lm -lpthread -o "$TRAIN_BIN"
    echo "Built: ./$TRAIN_BIN"
    exit 0
fi

CUDA_HOME=${CUDA_HOME:-${CUDA_PATH:-$(dirname "$(dirname "$(which nvcc)")")}}
# NCCL include/lib fallback.
# Needed when NCCL is provided by the nvidia-nccl-cu12 wheel in the active venv.
NCCL_IFLAG=""
NCCL_LFLAG=""
NCCL_LIB="-lnccl"
for dir in /usr/include /usr/local/cuda/include; do
    if [ -f "$dir/nccl.h" ]; then NCCL_IFLAG="-I$dir"; break; fi
done
for dir in /usr/lib/x86_64-linux-gnu /usr/local/cuda/lib64; do
    if [ -f "$dir/libnccl.so" ]; then
        NCCL_LFLAG="-L$dir"
        NCCL_LIB="-lnccl"
        break
    elif [ -f "$dir/libnccl.so.2" ]; then
        NCCL_LFLAG="-L$dir"
        NCCL_LIB="-l:libnccl.so.2"
        break
    fi
done
if [ -z "$NCCL_IFLAG" ]; then
    NCCL_IFLAG=$(python3 -c "import nvidia.nccl, os; print('-I' + os.path.join(nvidia.nccl.__path__[0], 'include'))" 2>/dev/null || python -c "import nvidia.nccl, os; print('-I' + os.path.join(nvidia.nccl.__path__[0], 'include'))" 2>/dev/null || echo "")
fi
if [ -z "$NCCL_LFLAG" ]; then
    NCCL_LIBDIR=$(python3 -c "import nvidia.nccl, os; print(os.path.join(nvidia.nccl.__path__[0], 'lib'))" 2>/dev/null || python -c "import nvidia.nccl, os; print(os.path.join(nvidia.nccl.__path__[0], 'lib'))" 2>/dev/null || echo "")
    if [ -n "$NCCL_LIBDIR" ]; then
        NCCL_LFLAG="-L$NCCL_LIBDIR -Xlinker -rpath -Xlinker $NCCL_LIBDIR"
        if [ ! -f "$NCCL_LIBDIR/libnccl.so" ] && [ -f "$NCCL_LIBDIR/libnccl.so.2" ]; then
            NCCL_LIB="-l:libnccl.so.2"
        fi
    fi
fi
CUDA_STUBS_LFLAG=""
if [ -d "$CUDA_HOME/lib64/stubs" ]; then
    CUDA_STUBS_LFLAG="-L$CUDA_HOME/lib64/stubs"
fi

export CCACHE_DIR="${CCACHE_DIR:-$HOME/.ccache}"
export CCACHE_BASEDIR="$(pwd)"
export CCACHE_COMPILERCHECK=content
NVCC_RAW="$CUDA_HOME/bin/nvcc"
NVCC="$(command -v ccache >/dev/null && echo "ccache $NVCC_RAW" || echo "$NVCC_RAW")"
CC="${CC:-$(command -v ccache >/dev/null && echo 'ccache clang' || echo 'clang')}"
ARCH=${NVCC_ARCH:-native}

CUDA_ARCH_FLAGS=()
CUDA_ARCH_LABEL=""
CUDA_ARCH_SLUG=""
resolve_cuda_arch_flags() {
    local spec="$1"
    local normalized="${spec//;/,}"
    local IFS=','
    local raw_items=()
    read -ra raw_items <<< "$normalized"
    local items=()
    local item
    for item in "${raw_items[@]}"; do
        item="${item#"${item%%[![:space:]]*}"}"
        item="${item%"${item##*[![:space:]]}"}"
        [ -n "$item" ] && items+=("$item")
    done
    if [ "${#items[@]}" -eq 0 ]; then
        items=("native")
    fi
    CUDA_ARCH_FLAGS=()
    CUDA_ARCH_LABEL=$(IFS=','; echo "${items[*]}")
    CUDA_ARCH_SLUG=$(printf '%s' "$CUDA_ARCH_LABEL" | tr ',;+ ' '____')
    if [ "${#items[@]}" -eq 1 ] && [[ "${items[0]}" != *+ptx ]]; then
        item="${items[0]}"
        if [ "$item" = "native" ] || [ "$item" = "all" ] || [ "$item" = "all-major" ] \
                || [[ "$item" =~ ^sm_([0-9]+[a-z]?)$ ]] \
                || [[ "$item" =~ ^compute_([0-9]+[a-z]?)$ ]]; then
            CUDA_ARCH_FLAGS=("-arch=$item")
            return 0
        fi
        echo "Error: invalid CUDA arch item '$item' in '--arch=$spec'" >&2
        exit 1
    fi
    for item in "${items[@]}"; do
        if [ "$item" = "native" ]; then
            CUDA_ARCH_FLAGS+=("-arch=native")
        elif [[ "$item" =~ ^sm_([0-9]+[a-z]?)\+ptx$ ]]; then
            local cc="${BASH_REMATCH[1]}"
            CUDA_ARCH_FLAGS+=(-gencode "arch=compute_${cc},code=[sm_${cc},compute_${cc}]")
        elif [[ "$item" =~ ^sm_([0-9]+[a-z]?)$ ]]; then
            local cc="${BASH_REMATCH[1]}"
            CUDA_ARCH_FLAGS+=(-gencode "arch=compute_${cc},code=sm_${cc}")
        elif [[ "$item" =~ ^compute_([0-9]+[a-z]?)$ ]]; then
            local cc="${BASH_REMATCH[1]}"
            CUDA_ARCH_FLAGS+=(-gencode "arch=compute_${cc},code=compute_${cc}")
        else
            echo "Error: invalid CUDA arch item '$item' in '--arch=$spec'" >&2
            exit 1
        fi
    done
}
resolve_cuda_arch_flags "$ARCH"

# CPU and CUDA envs are separate sources. --cu selects the .cu; default is .h.
# Only one is compiled in (never both).
if [ "$USE_GPU_ENV" = "1" ]; then
    ENV_HEADER="$SRC_DIR/$ENV.cu"
    if [ ! -f "$ENV_HEADER" ]; then
        echo "Error: --cu requires $ENV_HEADER"
        exit 1
    fi
else
    ENV_HEADER="$SRC_DIR/$ENV.h"
fi
mkdir -p build
if ! grep -q 'typedef[[:space:]].*obs_t' "$ENV_HEADER" 2>/dev/null; then
    echo "Error: $ENV_HEADER must typedef obs_t"
    exit 1
fi

ENV_COMPILE_FLAGS=(-DENV_HEADER=\"$ENV_HEADER\")

MODE=${MODE:-native}

# Brace-init narrowing (host -Wno-narrowing + nvcc #2361) and unreachable
# code in env headers (clang -Wunreachable-code, nvcc #111/#128).
NVCC_NARROW=(
    -Xcompiler=-Wno-narrowing
    -Xcompiler=-Wno-unreachable-code
    --diag-suppress=2361
    --diag-suppress=111
    --diag-suppress=128
)
if [ "$ENV" = "brotato" ]; then
    # REQUIRED for CPU/CUDA parity, not a style choice: the shared core must not
    # contract a multiply-add on either side of the comparison. The device pass
    # would otherwise fuse x*y+z into ffma (breaking bit-exactness against the
    # host pass and against ocean/brotato/brotato_math_cuda.h, whose glibc-exact
    # transcendentals reproduce libm's *uncontracted* arithmetic plus the exact
    # FMAs glibc itself emitted), and the host pass would fuse under
    # -ffp-contract=fast. tests/test_brotato_cuda.cu documents the same flags.
    NVCC_NARROW+=(--fmad=false -Xcompiler=-ffp-contract=off)
    # Opt-in ptxas fast-compile for memory-constrained environments (e.g. Colab L4 53 GB without swap).
    # Default stays off so local CUDA gate SPS and parity measurements use unaltered ptxas codegen.
    if [ -n "${PTXAS_FAST_COMPILE:-}" ] && [ "${PTXAS_FAST_COMPILE}" != "0" ] && "$CUDA_HOME/bin/ptxas" --help 2>&1 | grep -q -- '--Ofast-compile'; then
        NVCC_NARROW+=("-Xptxas=--Ofast-compile=${PTXAS_FAST_COMPILE},--allow-expensive-optimizations=false")
    fi
    # The CPU-side builds (--cpu, and clang's -mavx2 -mfma SIMD_FLAGS) must not
    # contract either, or the CPU binary stops matching the CUDA/Metal backends.
    # Measured with tests/brotato_traj_hash.cpp over 1500 steps x 8 envs:
    #   clang -O2 -mavx2 -mfma                 -> hash 29e02cff137f31bf
    #   clang -O2 -mavx2 -mfma -ffp-contract=off -> hash 95ea129f26338e84
    #   g++   -O2 -ffp-contract=off              -> hash 95ea129f26338e84
    # i.e. clang contracted somewhere in the core and disagreed with the
    # uncontracted definition the GPU paths use. Godot's GDScript has no FMA
    # contraction either, so the uncontracted form is also the game-faithful one.
    CLANG_OPT+=(-ffp-contract=off)
    # COMPILE TIME (measured on this host, sm_120, nvcc 13.4).  `ptxas -v` prints
    # a per-function "Compile time"; on this tree it is:
    #   bt_gpu_step_kernel   ~500 s    <- ~90% of the whole ptxas run, per TU
    #   bt_gpu_init_kernel   15-31 s
    #   bt_gpu_reset_kernel  16-27 s
    #   every other function <1 s each
    # so one brotato TU costs ~9 min of ptxas / ~10.5 min of nvcc.  It is not the
    # PTX volume and not the opt level: -Xptxas -O2 and -O1 measured the same
    # ~8-9 min, because the sink is whatever ptxas does to the step kernel's
    # inlined hot path (bt_core_step and its callees).
    # bt_enter_wave / bt_core_reset are still kept out of line for __CUDACC__
    # (brotato_core.h): that took the cold path out of the PTX three times over
    # (554,479 -> 428,517 PTX lines; bt_gpu_reset_kernel/bt_gpu_init_kernel
    # 74,203/74,094 -> 9,322/9,247 lines, ~5 MB less PTX) at zero runtime cost --
    # the step kernel's 254 registers / 6048 B stack are byte-for-byte the same
    # before and after -- but it does not by itself cut the ~500 s, because that
    # is the step kernel's own compile.
    # The lever that actually matters for this tree is paying those ~500 s once
    # per tree instead of once per test TU: a separate device TU for the kernel +
    # -rdc + nvlink, or at least ccache in front of the test compiles (build.sh
    # already routes nvcc through ccache).  Whatever you add must keep
    # --fmad=false / -ffp-contract=off (CPU/CUDA parity depends on both).
fi

if [ "$MODE" = "native" ]; then
    if [ -n "$OUT" ]; then
        TRAIN_BIN="$OUT"
    elif [ -n "$USER_OUTPUT_NAME" ]; then
        TRAIN_BIN="$USER_OUTPUT_NAME"
    else
        TRAIN_BIN="puffer"
    fi
    if [ "$SNAKE_RAW" = "1" ]; then
        EXTRA_CFLAGS+=(-DSNAKE_ONEHOT=0)
    fi
    mkdir -p "$(dirname "$TRAIN_BIN")"

    if [ "$ENV" = "brotato" ] && [ "$USE_GPU_ENV" = "1" ]; then
        NVCC_VER=$("$NVCC_RAW" --version 2>/dev/null | sed -n 's/.*V\([0-9][0-9.]*\).*/\1/p' | head -n 1)
        NVCC_VER=${NVCC_VER:-unknown}
        OPT_SIG="arch=${CUDA_ARCH_LABEL}|dbg=${DEBUG:-0}|prec=${PRECISION:-bf16}|fast=${PTXAS_FAST_COMPILE:-0}|nvcc=${NVCC_VER}|opt=${NVCC_OPT}|extra=${EXTRA_CFLAGS[*]}|narrow=${NVCC_NARROW[*]}"
        OPT_HASH=$(printf '%s' "$OPT_SIG" | sha256sum | cut -c1-12)
        OBJ_DIR="build/cuda_objs/brotato_${CUDA_ARCH_SLUG}_${OPT_HASH}"
        mkdir -p "$OBJ_DIR"

        dep_is_fresh() {
            local obj="$1" dep="$2"
            [ "$FORCE_REBUILD" = "1" ] && return 1
            [ -f "$obj" ] && [ -f "$dep" ] || return 1
            python3 - "$obj" "$dep" <<'PY'
import os, sys
obj, dep = sys.argv[1], sys.argv[2]
try:
    obj_mtime = os.path.getmtime(obj)
    raw = open(dep, "r", encoding="utf-8", errors="replace").read()
except OSError:
    sys.exit(1)
joined = raw.replace("\\\r\n", " ").replace("\\\n", " ")
colon = joined.find(":")
if colon < 0:
    sys.exit(1)
rhs = joined[colon + 1:]
deps = []
buf = []
i = 0
n = len(rhs)
while i < n:
    ch = rhs[i]
    if ch == "\\" and i + 1 < n and rhs[i + 1] in (" ", "\t", "#", "$", "\\"):
        buf.append(rhs[i + 1])
        i += 2
        continue
    if ch in (" ", "\t", "\r", "\n"):
        if buf:
            deps.append("".join(buf))
            buf = []
        i += 1
        continue
    buf.append(ch)
    i += 1
if buf:
    deps.append("".join(buf))
if not deps:
    sys.exit(1)
for p in deps:
    if not os.path.exists(p) or os.path.getmtime(p) > obj_mtime:
        sys.exit(1)
sys.exit(0)
PY
        }

        COMMON_CU_FLAGS=(
            $NVCC_OPT "${CUDA_ARCH_FLAGS[@]}" -std=c++17
            -I. -Isrc -I"$SRC_DIR" -Ivendor
            "${INCLUDES[@]}"
            -I"$CUDA_HOME/include" -I"$CUDA_HOME/include/cccl" $NCCL_IFLAG -I"$RAYLIB_NAME/include"
            -DPUFFER_BROTATO_SPLIT_TU
            -DENV_NAME=brotato
            -DPUFFER_ENV_NAME=\"brotato\"
            -Xcompiler=-DPLATFORM_DESKTOP
            -Xcompiler=-fopenmp
            "${NVCC_NARROW[@]}"
            "${EXTRA_CFLAGS[@]}"
            $PRECISION
        )

        LIGHT_UNITS=(pufferl brotato_net)
        HEAVY_UNITS=(brotato_env brotato_eval)
        unit_src() {
            case "$1" in
                pufferl)      echo "src/pufferl.cu" ;;
                brotato_net)  echo "ocean/brotato/brotato_net.cu" ;;
                brotato_env)  echo "ocean/brotato/brotato.cu" ;;
                brotato_eval) echo "ocean/brotato/brotato_gpu_eval.cu" ;;
            esac
        }
        compile_unit() {
            local unit="$1"
            local src
            src=$(unit_src "$unit")
            local obj="$OBJ_DIR/${unit}.o"
            local dep="$OBJ_DIR/${unit}.d"
            local unit_flags=()
            if [ "$unit" = "pufferl" ]; then
                unit_flags+=(-DPUFFERLIB_BUILD_MAIN)
            fi
            $NVCC "${COMMON_CU_FLAGS[@]}" "${unit_flags[@]}" -MD -MF "$dep" -c "$src" -o "$obj"
        }

        REBUILT_ANY=0
        PIDS=()
        PID_UNITS=()
        LIGHT_TO_BUILD=()
        HEAVY_TO_BUILD=()
        for u in "${LIGHT_UNITS[@]}"; do
            if dep_is_fresh "$OBJ_DIR/${u}.o" "$OBJ_DIR/${u}.d"; then
                echo "[skip] ${u}.o (up to date)"
            else
                echo "[build] ${u}.o"
                LIGHT_TO_BUILD+=("$u")
                REBUILT_ANY=1
            fi
        done
        for u in "${HEAVY_UNITS[@]}"; do
            if dep_is_fresh "$OBJ_DIR/${u}.o" "$OBJ_DIR/${u}.d"; then
                echo "[skip] ${u}.o (up to date)"
            else
                echo "[build] ${u}.o"
                HEAVY_TO_BUILD+=("$u")
                REBUILT_ANY=1
            fi
        done

        # Protect low-memory hosts from OOM when full-opt ptxas runs two heavy simulation TUs at once.
        HEAVY_JOBS=2
        if [ -n "${PUFFER_CUDA_BUILD_JOBS:-}" ]; then
            HEAVY_JOBS="${PUFFER_CUDA_BUILD_JOBS}"
        elif [ -z "${PTXAS_FAST_COMPILE:-}" ] || [ "${PTXAS_FAST_COMPILE}" = "0" ]; then
            MEM_AVAIL_KB=$(awk '/^MemAvailable:/ {print $2; exit}' /proc/meminfo 2>/dev/null || echo 0)
            MEM_AVAIL_GB=$((MEM_AVAIL_KB / 1024 / 1024))
            if [ "$MEM_AVAIL_GB" -lt 40 ]; then
                HEAVY_JOBS=1
            fi
        fi
        [ "$HEAVY_JOBS" -lt 1 ] && HEAVY_JOBS=1

        for u in "${LIGHT_TO_BUILD[@]}"; do
            compile_unit "$u" &
            PIDS+=($!)
            PID_UNITS+=("$u")
        done

        BUILD_FAIL=0
        if [ "$HEAVY_JOBS" -ge 2 ]; then
            for u in "${HEAVY_TO_BUILD[@]}"; do
                compile_unit "$u" &
                PIDS+=($!)
                PID_UNITS+=("$u")
            done
        else
            for u in "${HEAVY_TO_BUILD[@]}"; do
                if ! compile_unit "$u"; then
                    echo "Error: failed to compile ${u}.o" >&2
                    BUILD_FAIL=1
                    break
                fi
            done
        fi

        for idx in "${!PIDS[@]}"; do
            if ! wait "${PIDS[$idx]}"; then
                echo "Error: failed to compile ${PID_UNITS[$idx]}.o" >&2
                BUILD_FAIL=1
            fi
        done
        if [ "$BUILD_FAIL" != "0" ]; then
            exit 1
        fi

        # Standalone host-only metadata object keeps all four .cu TUs commit-independent.
        PUFFER_GIT_COMMIT="unknown"
        PUFFER_BUILD_INPUTS_HASH="unknown"
        PUFFER_LAYOUT_HASH="none"
        if _binfo_shell=$(python3 tools/brotato_train_meta.py --puffer-dir "$(pwd)" build-info --shell 2>/dev/null); then
            eval "$_binfo_shell"
        fi
        BUILD_INFO_STAMP="$OBJ_DIR/build_info.stamp"
        BUILD_INFO_OBJ="$OBJ_DIR/build_info.o"
        STAMP_CONTENT=$(printf 'commit=%s\ninputs=%s\narch=%s\nnvcc=%s\nlayout=%s\n' \
            "$PUFFER_GIT_COMMIT" "$PUFFER_BUILD_INPUTS_HASH" "$CUDA_ARCH_LABEL" "$NVCC_VER" "$PUFFER_LAYOUT_HASH")
        NEED_BUILD_INFO=0
        if [ "$FORCE_REBUILD" = "1" ] || [ ! -f "$BUILD_INFO_OBJ" ] || [ ! -f "$BUILD_INFO_STAMP" ]; then
            NEED_BUILD_INFO=1
        elif [ "$(cat "$BUILD_INFO_STAMP")" != "$STAMP_CONTENT" ]; then
            NEED_BUILD_INFO=1
        elif [ src/puffer_build_info.c -nt "$BUILD_INFO_OBJ" ] || [ src/puffer_build_info.h -nt "$BUILD_INFO_OBJ" ]; then
            NEED_BUILD_INFO=1
        fi
        if [ "$NEED_BUILD_INFO" = "1" ]; then
            echo "[build] build_info.o"
            $CC -O2 -I./src \
                -DPUFFER_GIT_COMMIT="\"$PUFFER_GIT_COMMIT\"" \
                -DPUFFER_BUILD_INPUTS_HASH="\"$PUFFER_BUILD_INPUTS_HASH\"" \
                -DPUFFER_CUDA_ARCH="\"$CUDA_ARCH_LABEL\"" \
                -DPUFFER_NVCC_VERSION="\"$NVCC_VER\"" \
                -DPUFFER_LAYOUT_HASH="\"$PUFFER_LAYOUT_HASH\"" \
                -c src/puffer_build_info.c -o "$BUILD_INFO_OBJ"
            printf '%s\n' "$STAMP_CONTENT" > "$BUILD_INFO_STAMP"
            REBUILT_ANY=1
        else
            echo "[skip] build_info.o (up to date)"
        fi

        ALL_OBJS=(
            "$OBJ_DIR/pufferl.o"
            "$OBJ_DIR/brotato_net.o"
            "$OBJ_DIR/brotato_env.o"
            "$OBJ_DIR/brotato_eval.o"
            "$BUILD_INFO_OBJ"
        )
        NEED_LINK=0
        if [ "$FORCE_REBUILD" = "1" ] || [ "$REBUILT_ANY" = "1" ] || [ ! -f "$TRAIN_BIN" ]; then
            NEED_LINK=1
        else
            for dep_item in "${ALL_OBJS[@]}" "${LINK_ARCHIVES[@]}"; do
                if [ "$dep_item" -nt "$TRAIN_BIN" ]; then
                    NEED_LINK=1
                    break
                fi
            done
        fi
        if [ "$NEED_LINK" = "1" ]; then
            echo "[link] -> $TRAIN_BIN"
            "$NVCC_RAW" $LINK_OPT "${CUDA_ARCH_FLAGS[@]}" \
                "${ALL_OBJS[@]}" \
                "${LINK_ARCHIVES[@]}" \
                -L"$CUDA_HOME/lib64" $CUDA_STUBS_LFLAG $NCCL_LFLAG \
                "${EXTRA_LDFLAGS[@]}" \
                -lcudart $NCCL_LIB -lnvidia-ml -lcublas -lcusolver -lcurand \
                -lm -Xlinker=-lpthread $OMP_LIB "${STANDALONE_LDFLAGS[@]}" \
                -o "$TRAIN_BIN"
            echo "Built: ./$TRAIN_BIN"
        else
            echo "[skip] $TRAIN_BIN (up to date)"
            echo "Built: ./$TRAIN_BIN"
        fi
        exit 0
    fi

    OSRS_RENDER_OBJECT=""
    case "$ENV" in
        osrs_*)
            OSRS_RENDER_OBJECT="build/osrs_puffer_render.o"
            ENV_COMPILE_FLAGS+=(-DOSRS_PUFFER_RENDER)
            $CC $LINK_OPT "${CLANG_WARN[@]}" "${SIMD_FLAGS[@]}" -std=c11 \
                -Wno-unused-function \
                -D_POSIX_C_SOURCE=200809L \
                -I. -Isrc -I$SRC_DIR -Ivendor \
                "${INCLUDES[@]}" \
                -DPLATFORM_DESKTOP \
                -c ocean/osrs/osrs_puffer_render.c \
                -o "$OSRS_RENDER_OBJECT"
            ;;
    esac
    echo "Compiling $ENV_HEADER -> $TRAIN_BIN..."
    $NVCC $NVCC_OPT "${CUDA_ARCH_FLAGS[@]}" -std=c++17 \
        -I. -Isrc -I$SRC_DIR -Ivendor \
        "${INCLUDES[@]}" \
        -I$CUDA_HOME/include -I$CUDA_HOME/include/cccl $NCCL_IFLAG -I$RAYLIB_NAME/include \
	    "${ENV_COMPILE_FLAGS[@]}" \
	    -DENV_NAME=$ENV \
	    -DPUFFER_ENV_NAME=\"$ENV\" \
	    -DPUFFERLIB_BUILD_MAIN \
	    -Xcompiler=-DPLATFORM_DESKTOP \
	    -Xcompiler=-fopenmp \
	    "${NVCC_NARROW[@]}" \
	    "${EXTRA_CFLAGS[@]}" \
	    $PRECISION \
	    src/pufferl.cu \
        $EXTRA_SRC \
        $OSRS_RENDER_OBJECT \
        "${LINK_ARCHIVES[@]}" \
        -L$CUDA_HOME/lib64 $CUDA_STUBS_LFLAG $NCCL_LFLAG \
        "${EXTRA_LDFLAGS[@]}" \
        -lcudart $NCCL_LIB -lnvidia-ml -lcublas -lcusolver -lcurand \
        -lm -Xlinker=-lpthread $OMP_LIB "${STANDALONE_LDFLAGS[@]}" \
        -o "$TRAIN_BIN"
    echo "Built: ./$TRAIN_BIN"

elif [ "$MODE" = "profile" ]; then
    PROFILE_BIN="build/profile_${ENV}"
    echo "Compiling $ENV_HEADER -> $PROFILE_BIN..."
    $NVCC $NVCC_OPT "${CUDA_ARCH_FLAGS[@]}" -std=c++17 \
        -I. -Isrc -I$SRC_DIR -Ivendor \
        "${INCLUDES[@]}" \
        -I$CUDA_HOME/include -I$CUDA_HOME/include/cccl $NCCL_IFLAG -I$RAYLIB_NAME/include \
        "${ENV_COMPILE_FLAGS[@]}" \
        -DENV_NAME=$ENV \
	    -DPUFFER_ENV_NAME=\"$ENV\" \
        -Xcompiler=-DPLATFORM_DESKTOP \
	    "${NVCC_NARROW[@]}" \
	    "${EXTRA_CFLAGS[@]}" \
        $PRECISION \
        -Xcompiler=-fopenmp \
        tests/profile_kernels.cu \
        "$RAYLIB_A" \
        -L$CUDA_HOME/lib64 $CUDA_STUBS_LFLAG $NCCL_LFLAG \
        $NCCL_LIB -lnvidia-ml -lcublas -lcusolver -lcurand \
        -lGL -lm -Xlinker=-lpthread $OMP_LIB \
        -o "$PROFILE_BIN"
    echo "Built: ./$PROFILE_BIN"
fi
