#!/bin/sh
# Build the NBT Updater phone app (android/) in a public Android SDK container: no SDK or JDK needed on the PC.
# Output: build/NbtUpdater.apk, signed with the debug key (or with your own key when android/keystore.properties exists).
set -e
REPO=$(cd "$(dirname "$0")/.." && pwd)
IMAGE=${ANDROID_IMAGE:-ghcr.io/cirruslabs/android-sdk:34}
mkdir -p "$REPO/build/android-gradle"
docker run --rm --user "$(id -u):$(id -g)" -e HOME=/tmp -e GRADLE_USER_HOME=/repo/build/android-gradle \
    -v "$REPO:/repo" -w /repo/android "$IMAGE" ./gradlew --no-daemon -q assembleRelease
cp "$REPO/android/app/build/outputs/apk/release/app-release.apk" "$REPO/build/NbtUpdater.apk"
ls -l "$REPO/build/NbtUpdater.apk"
