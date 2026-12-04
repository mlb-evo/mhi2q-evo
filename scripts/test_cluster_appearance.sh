#!/bin/bash
set -euo pipefail
case "$0" in */*) script_dir=${0%/*};; *) script_dir=.;; esac
cd "$script_dir/.."
docker run --rm --network none -v "$PWD":/src:ro eclipse-temurin:8-jdk-jammy bash -c '
  set -e
  mkdir -p /tmp/classes
  find /src/tests/appearance_java_stubs -name "*.java" > /tmp/sources
  echo /src/tests/map_probe_java_stubs/com/luka/carplay/framework/Log.java >> /tmp/sources
  echo /src/java_patch/com/luka/carplay/core/ClusterAppearance.java >> /tmp/sources
  echo /src/tests/ClusterAppearanceTest.java >> /tmp/sources
  javac -source 1.4 -target 1.4 -Xlint:-options -d /tmp/classes @/tmp/sources
  java -cp /tmp/classes com.luka.carplay.core.ClusterAppearanceTest
'
