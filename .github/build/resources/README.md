# Build resources

Files the upstream source zip lacks, made for this repository and copied into the builds:

- `Animal.dat`: the picture of FreeFileSync's first-start welcome dialog (`ui/small_dlgs.cpp` loads `Resources/Animal.dat` as a JPEG). Upstream ships its own picture only in the official binary packages, under an unclear license, so this is an original image (a cartoon cat drawn with ImageMagick primitives, 256 × 256), released under the repository's license. The macOS app bundles (`FreeFileSync/Source/mac_bundle.sh`) and the Linux packages (`package.sh`) copy it into `Resources/` when the build tree has none.
- `FreeFileSync-macos.png`, `RealTimeSync-macos.png`: the 1024 × 1024 icons of the macOS app bundles, which `FreeFileSync/Source/mac_bundle.sh` turns into `Contents/Resources/<app>.icns` (all sizes from 16 to 1024 px). Made by `../make-mac-icon.mm` from the 128 px `FreeFileSync.png` and `RealTimeSync.png` in `FreeFileSync/Build/Resources/Icons.zip` (upstream's artwork from the source zip, the largest the repository has; nothing is taken from the official binaries): the image is enlarged with xBRZ, which keeps the arrows' edges sharp, and placed on a white rounded square in Apple's icon grid (824 px in the 1024 px canvas), since macOS 26 and later draw an icon that doesn't fill that grid on a gray plate. To remake them on a Mac, from the repository root:

  ```bash
  clang++ -std=c++20 -O2 -fobjc-arc -I. .github/build/make-mac-icon.mm xBRZ/src/xbrz.cpp -framework AppKit -o /tmp/make-mac-icon
  for app in FreeFileSync RealTimeSync; do unzip -p FreeFileSync/Build/Resources/Icons.zip $app.png > /tmp/$app.png && /tmp/make-mac-icon /tmp/$app.png .github/build/resources/$app-macos.png; done
  ```
