#!/usr/bin/env bash
# build_baselines.sh — Build all C/C++ baseline dependencies for RT-LEX evaluation.
# Header-only libraries (ALEX, LIPP, PGM-index, MCAP) require no compilation.
set -e

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
NPROC="$(nproc)"

cd "$SCRIPT_DIR"

echo "=========================================="
echo " RT-LEX Baselines Builder"
echo " Using $NPROC parallel jobs"
echo "=========================================="

# ---- 1. SQLite (autoconf) ----
echo ""
echo "[1/5] Building SQLite ..."
cd "$SCRIPT_DIR/sqlite-autoconf-3510200"
if [ ! -f libsqlite3.a ]; then
    ./configure --disable-shared --quiet
    make -j"$NPROC"
    echo "  -> libsqlite3.a built."
else
    echo "  -> libsqlite3.a already exists, skipping."
fi

# ---- 2. RocksDB (static library) ----
echo ""
echo "[2/5] Building RocksDB ..."
cd "$SCRIPT_DIR/rocksdb"
if [ ! -f librocksdb.a ]; then
    make static_lib -j"$NPROC"
    echo "  -> librocksdb.a built."
else
    echo "  -> librocksdb.a already exists, skipping."
fi

# ---- 3. LMDB ----
echo ""
echo "[3/5] Building LMDB ..."
cd "$SCRIPT_DIR/lmdb/liblmdb"
if [ ! -f liblmdb.a ]; then
    make -j"$NPROC"
    echo "  -> liblmdb.a built."
else
    echo "  -> liblmdb.a already exists, skipping."
fi

# ---- 4. ROSfs (CMake) ----
echo ""
echo "[4/5] Building ROSfs ..."
cd "$SCRIPT_DIR/rosfs"
mkdir -p build && cd build
if [ ! -f librosfs.a ]; then
    cmake .. -DCMAKE_BUILD_TYPE=Release
    make -j"$NPROC"
    echo "  -> librosfs.a built."
else
    echo "  -> librosfs.a already exists, skipping."
fi

# ---- 5. rosbag (CMake) ----
echo ""
echo "[5/5] Building rosbag ..."
cd "$SCRIPT_DIR/rosbag"
mkdir -p build && cd build
if [ ! -f librosbag_core.a ]; then
    cmake .. -DCMAKE_BUILD_TYPE=Release
    make -j"$NPROC"
    echo "  -> librosbag_core.a built."
else
    echo "  -> librosbag_core.a already exists, skipping."
fi

echo ""
echo "=========================================="
echo " All baselines built successfully."
echo "=========================================="
echo ""
echo "Header-only (no build needed): ALEX, LIPP, PGM-index, MCAP"
echo "Note: WiredTiger ships pre-built (baselines/wiredtiger/build/libwiredtiger.a)."
