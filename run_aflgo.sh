#!/bin/bash
set -e

# Setup environment variables and directories
ROOT_DIR=$PWD
AFLGO=$ROOT_DIR/aflgo
BUILD_DIR=$ROOT_DIR/build
TMP_DIR=$ROOT_DIR/temp_aflgo
OUT_DIR=$ROOT_DIR/out_fuzz

echo "[*] Cleaning previous artifacts..."
rm -rf $BUILD_DIR $TMP_DIR $OUT_DIR
mkdir -p $BUILD_DIR $TMP_DIR $OUT_DIR
mkdir -p $TMP_DIR/dot-files

echo "[*] Setting target locations (pointing to bug sink functions in bugs.cpp)..."
TARGET_FUNCS=(
    bug_null_deref
    bug_divide_by_zero
    bug_abort
    bug_bad_function_pointer
    bug_oob_stack_write
    bug_use_after_free
    bug_heap_oob_write
    bug_uncaught_exception
)

: > $TMP_DIR/BBtargets.txt
for fn in "${TARGET_FUNCS[@]}"; do
    line=$(grep -n "void ${fn}()" fuzz/bugs.cpp | head -n1 | cut -d: -f1)
    if [ -n "$line" ]; then
        echo "bugs.cpp:${line}" >> $TMP_DIR/BBtargets.txt
    fi
done

export CC=$AFLGO/instrument/aflgo-clang
export CXX=$AFLGO/instrument/aflgo-clang++

# AFLGo is a two-pass compilation process:
# 1. Compile to extract the Control Flow Graphs (CFG) and Call Graphs (CG)
echo "[*] Phase 1: Generating CG and CFGs..."
export CXXFLAGS_PASS1="-std=c++17 -O0 -g -targets=$TMP_DIR/BBtargets.txt -outdir=$TMP_DIR -flto -fuse-ld=gold -Wl,-plugin-opt=save-temps"
$CXX $CXXFLAGS_PASS1 fuzz/main.cpp fuzz/http_target.cpp fuzz/bugs.cpp -o $BUILD_DIR/mini_http_fuzz_pass1

# 2. Run the Python script to compute basic block distances to the targets
echo "[*] Phase 2: Calculating distances..."
# Ensure the python environment is set up (you might need python3 and specific packages like networkx)
python3 $AFLGO/distance/gen_distance_fast.py $BUILD_DIR $TMP_DIR mini_http_fuzz_pass1

# 3. Re-compile the project injecting distance values into the basic blocks
echo "[*] Phase 3: Instrumenting target with distance..."
export CXXFLAGS_PASS2="-std=c++17 -O0 -g -distance=$TMP_DIR/distance.cfg.txt -outdir=$TMP_DIR -flto -fuse-ld=gold -Wl,-plugin-opt=save-temps"
$CXX $CXXFLAGS_PASS2 fuzz/main.cpp fuzz/http_target.cpp fuzz/bugs.cpp -o $BUILD_DIR/mini_http_fuzz

echo "[*] Phase 4: Starting AFLGo fuzzer..."
export AFLGO_INST_RATIO=100
export AFL_SKIP_CPUFREQ=1 # Prevents frequency scaling errors in VMs/WSL
export AFL_SKIP_CRASHES=1 # Tells AFL to ignore seeds that already crash the binary

# Just in case seeds directory is empty, fallback to a dummy seed
if [ ! -d "fuzz/seeds" ] || [ -z "\$(ls -A fuzz/seeds)" ]; then
    mkdir -p fuzz/seeds
    echo "dummy seed" > fuzz/seeds/seed.txt
fi

# Run afl-fuzz
$AFLGO/afl-2.57b/afl-fuzz -m none -z exp -c 45m -i fuzz/seeds -o $OUT_DIR -- $BUILD_DIR/mini_http_fuzz @@
