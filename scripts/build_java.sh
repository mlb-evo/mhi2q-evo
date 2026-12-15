#!/bin/bash
#
# Build the canonical CarPlay Java patch — in Docker (no host JDK required).
#
#   ./scripts/build_java.sh [stock.jar]
#
# Input:  java_patch/ + an explicit firmware jar, or ../../Tools/jxe2jar (legacy default)
# Output: build/carplay_hook.jar
#
# An explicit jar must include OSGi (as the reconstructed P5092 image does).
# Targets 1.4 (jclfoun11 = Foundation 1.1) inside JDK 8, without a host JVM.
set -e

[ "$#" -le 1 ] || { echo "usage: ./scripts/build_java.sh [stock.jar]"; exit 2; }

IMG=eclipse-temurin:8-jdk-jammy
SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
PROJECT_DIR="$(cd "$SCRIPT_DIR/.." && pwd)"
CP=/firmware/stock.jar
CP_MOUNTS=()
if [ "$#" -eq 1 ]; then
  STOCK_JAR="$1"
else
  TOOLS_DIR="$PROJECT_DIR/../../Tools/jxe2jar"
  STOCK_JAR="$TOOLS_DIR/out/MU1316-combined-final.jar"
  CP="$CP:/tools/libs/org.osgi.framework-1.10.0.jar:/tools/libs/org.osgi.util.tracker-1.5.4.jar"
  CP_MOUNTS=(-v "$TOOLS_DIR":/tools:ro)
fi
[ -f "$STOCK_JAR" ] || { echo "ERROR: $STOCK_JAR not found"; exit 1; }
STOCK_JAR="$(cd "$(dirname "$STOCK_JAR")" && pwd)/$(basename "$STOCK_JAR")"
[ -d "$PROJECT_DIR/java_patch" ] || { echo "ERROR: java_patch/ not found"; exit 1; }
mkdir -p "$PROJECT_DIR/build"

# Reproducible build identity is computed on the host (git lives here), passed into the container.
BUILD_ID_RAW=${CARPLAY_BUILD_ID:-$(git -C "$PROJECT_DIR" describe --always --dirty 2>/dev/null || echo unknown)}
BUILD_ID=$(printf '%s' "$BUILD_ID_RAW" | tr -cd 'A-Za-z0-9._-')

echo "=== CarPlay Java Patch Build (Docker $IMG) ==="
echo "Stock classpath: $STOCK_JAR"

docker run --rm \
  --network none \
  -v "$PROJECT_DIR/java_patch":/src/java_patch:ro \
  -v "$PROJECT_DIR/java_resources":/src/java_resources:ro \
  -v "$PROJECT_DIR/tools/java_patch":/src/patch-tools:ro \
  -v "$PROJECT_DIR/build":/src/build \
  -v "$STOCK_JAR":/firmware/stock.jar:ro \
  "${CP_MOUNTS[@]}" \
  -e BUILD_ID="$BUILD_ID" \
  -e CP="$CP" \
  "$IMG" bash -c '
  set -e
  SRC=/src/java_patch
  OUT=/src/build/java/classes
  OUTJAR=/src/build/carplay_hook.jar
  rm -rf /src/build/java; mkdir -p "$OUT" /src/build
  SRCLIST=$(mktemp)
  find "$SRC" -name "*.java" -type f > "$SRCLIST"
  echo "Compiling $(wc -l < "$SRCLIST" | tr -d " ") files (target 1.4)..."

  # Generate a CarPlayApp copy with the real BUILD_ID; never edit the source tree.
  GEN=$(mktemp -d)
  mkdir -p "$GEN/com/luka/carplay/core"
  sed "s/@BUILD_ID@/$BUILD_ID/g" "$SRC/com/luka/carplay/core/CarPlayApp.java" > "$GEN/com/luka/carplay/core/CarPlayApp.java"
  grep -v "/com/luka/carplay/core/CarPlayApp.java$" "$SRCLIST" > "$SRCLIST.tmp"; mv "$SRCLIST.tmp" "$SRCLIST"
  printf "%s\n" "$GEN/com/luka/carplay/core/CarPlayApp.java" >> "$SRCLIST"

  javac -source 1.4 -target 1.4 -cp "$CP" -sourcepath "$GEN:$SRC" -d "$OUT" -Xlint:-options @"$SRCLIST"
  # Preserve the firmware SDS implementation; inject only the CarPlay idle-PTT branch.
  PATCH_TOOLS=$(mktemp -d)
  javac -XDignore.symbol.file -d "$PATCH_TOOLS" /src/patch-tools/PatchVoiceButton.java /src/patch-tools/PatchCarplayStartupTrace.java /src/patch-tools/VerifyCarplayStartupTrace.java /src/patch-tools/PatchPhoneReminder.java /src/patch-tools/PatchVehicleFuelSearch.java /src/patch-tools/PatchFilePlayerEntry.java
  java -cp "$PATCH_TOOLS" PatchVoiceButton /firmware/stock.jar "$OUT"
  java -cp "$PATCH_TOOLS" PatchCarplayStartupTrace /firmware/stock.jar "$OUT"
  java -cp "$PATCH_TOOLS" PatchPhoneReminder /firmware/stock.jar "$OUT"
  java -cp "$PATCH_TOOLS" PatchVehicleFuelSearch /firmware/stock.jar "$OUT"
  java -cp "$PATCH_TOOLS" PatchFilePlayerEntry /firmware/stock.jar "$OUT"
  # Generated VC text metrics/Unicode tables (VCTextData) ship inside the JAR.
  # Ordinary builds never read firmware fonts or run tools/generate_vc_text_data.py.
  cp -R /src/java_resources/. "$OUT/"
  (cd "$OUT" && jar cf "$OUTJAR" .)
  jar tf "$OUTJAR" | grep -qx "com/luka/carplay/rgd/vc-text.bin" || {
    echo "ERROR: vc-text.bin missing from $OUTJAR"; exit 1; }
  java -cp "$PATCH_TOOLS" VerifyCarplayStartupTrace /firmware/stock.jar "$OUTJAR"
  java -cp "$PATCH_TOOLS" PatchPhoneReminder --verify /firmware/stock.jar "$OUTJAR"
  java -cp "$PATCH_TOOLS" PatchVehicleFuelSearch --verify /firmware/stock.jar "$OUTJAR"
  java -cp "$PATCH_TOOLS" PatchFilePlayerEntry --verify /firmware/stock.jar "$OUTJAR"
  rm -rf /src/build/java
'

echo "Output: $PROJECT_DIR/build/carplay_hook.jar"
echo "Build ID: $BUILD_ID"
