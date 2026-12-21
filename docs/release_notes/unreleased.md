# Unreleased

*Draft; not released yet.*

## Distribution

- **No more Intel Mac wheels.** Wheels for macOS are built for Apple silicon
  (arm64) only. On an Intel Mac, `pip install mef3io` builds from the sdist,
  which needs a C++20 compiler (Xcode); 2.4.2 is the last release with Intel
  Mac wheels. Linux and Windows wheels are unchanged. The MATLAB MEX already
  shipped for Apple silicon only.

## Upgrading

Nothing to do on Linux, Windows or Apple silicon. On an Intel Mac, either
install Xcode's command-line tools so pip can build from the sdist, or pin
`mef3io==2.4.2`.
