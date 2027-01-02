#!/usr/bin/env bash
# translator/build.sh: the shader translator as one program of machine code, for Linux or macOS. Into bin/translate.
set -e
cd "$(dirname "$0")"
mkdir -p ../bin
one() { dotnet publish translate.csproj -r "$1" -c Release -o "out/$1" --nologo -v quiet; }
if [ "$(uname -s)" = Darwin ]; then
    one osx-arm64
    one osx-x64
    lipo -create out/osx-arm64/translate out/osx-x64/translate -output ../bin/translate
    strip -S -x ../bin/translate # what it takes from the system stays named in it
    codesign --force --sign - --identifier translate ../bin/translate
    shasum -a 256 ../bin/translate
else
    one linux-x64
    cp out/linux-x64/translate ../bin/translate
    sha256sum ../bin/translate
fi
