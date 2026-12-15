#!/bin/sh
# Synthetic test media for the media tests: test patterns and tones made by an ffmpeg CLI on
# this computer (Homebrew's on a Mac). Nothing from a game. Writes to $1 (default
# out/testmedia). The CLI is a host tool only: it is never put on an image.
set -eu
cd "$(dirname "$0")/.."
out=${1:-out/testmedia}
mkdir -p "$out"
ff="ffmpeg -nostdin -hide_banner -loglevel error -y"
# Clips: 4:3 as scraped previews usually are, 16:9, MPEG-4 Part 2, and HEVC (not decoded).
$ff -f lavfi -i testsrc2=size=320x240:rate=30 -f lavfi -i sine=frequency=440:sample_rate=44100 -t 6 \
  -c:v libx264 -profile:v main -pix_fmt yuv420p -g 30 -c:a aac -b:a 96k -shortest "$out/clip-320x240.mp4"
$ff -f lavfi -i testsrc2=size=640x480:rate=30 -f lavfi -i sine=frequency=440:sample_rate=48000 -t 6 \
  -c:v libx264 -profile:v main -pix_fmt yuv420p -g 30 -c:a aac -b:a 128k -shortest "$out/clip-640x480.mp4"
# The first one's tone, 1 s: played to its end where a test compares whole clips' sound.
$ff -f lavfi -i testsrc2=size=320x240:rate=30 -f lavfi -i sine=frequency=440:sample_rate=44100 -t 1 \
  -c:v libx264 -profile:v main -pix_fmt yuv420p -g 30 -c:a aac -b:a 96k -shortest "$out/clip-320x240-1s.mp4"
$ff -f lavfi -i testsrc2=size=480x270:rate=30 -t 6 -c:v libx264 -pix_fmt yuv420p -an "$out/clip-480x270-silent.mp4"
$ff -f lavfi -i testsrc2=size=320x240:rate=25 -t 4 -c:v mpeg4 -q:v 5 -an "$out/clip-mpeg4.mp4"
$ff -f lavfi -i testsrc2=size=320x240:rate=30 -t 2 -c:v libx265 -pix_fmt yuv420p -an "$out/clip-hevc.mp4" 2>/dev/null \
  || echo "no libx265 here: the HEVC case is skipped"
# Pictures: portrait box art size, a large one, alpha, palette, JPEG baseline and progressive.
$ff -f lavfi -i testsrc2=size=480x640 -frames:v 1 "$out/art-480x640.png"
$ff -f lavfi -i testsrc2=size=1500x2000 -frames:v 1 "$out/art-1500x2000.png"
$ff -f lavfi -i testsrc2=size=480x640 -frames:v 1 -q:v 3 "$out/art-480x640.jpg"
$ff -f lavfi -i testsrc2=size=1500x2000 -frames:v 1 -q:v 3 "$out/art-1500x2000.jpg"
$ff -f lavfi -i "color=c=red@0.5:size=200x200,format=rgba" -frames:v 1 "$out/art-alpha.png"
$ff -f lavfi -i testsrc2=size=160x144 -frames:v 1 -pix_fmt pal8 "$out/art-160x144-pal8.png"
# Photo-like noise: the worst case for PNG, near real scanned box art in size.
$ff -f lavfi -i testsrc2=size=500x700 -vf noise=alls=40:allf=u -frames:v 1 "$out/art-noisy-500x700.png"
$ff -f lavfi -i testsrc2=size=500x700 -vf noise=alls=40:allf=u -frames:v 1 -q:v 3 "$out/art-noisy-500x700.jpg"
# Solid colours, so that a test can check what reached the screen.
$ff -f lavfi -i "color=c=0x2040E0:size=240x320" -frames:v 1 -q:v 2 "$out/art-blue.jpg"
$ff -f lavfi -i "color=c=0x20C040:size=320x240:rate=30" -t 3 -c:v libx264 -pix_fmt yuv420p -an "$out/clip-green.mp4"
head -c 3000 "$out/art-480x640.png" > "$out/art-truncated.png"
printf 'not a picture' > "$out/art-text.png"
ls -l "$out"
