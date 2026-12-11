# Third-party notices

LexKey incorporates and modifies source code from the MIT-licensed QuickSay project by DarkKandaoMaster.

- Upstream source: https://github.com/DarkKandaoMaster/QuickSay
- License: MIT
- The original upstream license text is retained in LICENSE.
- The LexKey interface, password-vault integration, branding, and maintenance changes are maintained separately.

For backward compatibility with existing user backups, the internal backup markers QUICKSAY BACKUP and the JSON field quicksay_version are intentionally retained. They are data-format identifiers, not the product name or application identity.

## Additional components

- QHotkey 1.5.0 (BSD), upstream https://github.com/Skycoder42/QHotkey; bundled license at LexKey/QHotkey-1.5.0/LICENSE.
- QXlsx v1.5.1 (MIT), upstream https://github.com/QtExcel/QXlsx; pinned revision in LexKey/third_party/QXlsx/UPSTREAM.txt and bundled license.
- pinyin-data v0.16.1 (MIT), mozillazg, revision 056e333e26926c3f532519264ec32a6c71aafed2; resource attribution and license under LexKey/data/pinyin/.
- Qt 6.12.1, dynamic Qt Core/Gui/Widgets/SVG and plugins; official upstream source archives and SHA-256 evidence accompany the internal candidate.
- MinGW-w64/GCC 15.1 runtime, vendor license texts accompany the distribution.

These notices and upstream version correspondence are evidence, not a completed legal review. Public redistribution requires final applicable-license and corresponding-source review.

## Runtime dependencies
- QXlsx v1.5.1: MIT license, statically linked, licenses/QXlsx-MIT.txt; upstream https://github.com/QtExcel/QXlsx.
- QHotkey 1.5.0: BSD license, included in licenses/QHotkey-BSD.txt.
- Qt 6.12.1 (Qt Core, Gui, Widgets, SVG and related plugins): dynamically linked.
  License information: https://doc.qt.io/qt-6.12/licensing.html
  Upstream source: https://download.qt.io/archive/qt/6.12/6.12.1/submodules/
  The Qt source license texts, runtime notices, SPDX and CycloneDX SBOM files are included under licenses/evidence/. The companion LexKey-R83-Qt-source.zip contains the verified upstream qtbase/qtsvg 6.12.1 archives and provenance. Users may replace the dynamic Qt DLLs with compatible rebuilt versions; no restriction on reverse engineering for debugging those modifications is imposed here.
  Public redistribution requires review of exact corresponding source availability, applicable third-party notices, and LGPL obligations.
- MinGW-w64/GCC 15.1 runtime: included notices under licenses/gcc, licenses/mingw-w64 and licenses/winpthreads.
