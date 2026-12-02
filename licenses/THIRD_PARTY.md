# Third-party components

- Qt 6.8.3 Widgets/Core/Gui: dynamically linked open-source Qt. LGPL-3.0 terms and GPL-3.0 text are supplied here. Source: https://download.qt.io/archive/qt/6.8/6.8.3/submodules/qtbase-everywhere-src-6.8.3.tar.xz . Users may replace compatible Qt DLLs; the application C++ sources and CMake build instructions are supplied. Qt source repository: https://github.com/qt/qtbase/tree/v6.8.3 . Review Qt's module-specific notices before redistribution beyond the classroom.
- OpenCV 4.10.0: Apache-2.0. https://github.com/opencv/opencv/tree/4.10.0 . Binary distribution also contains third-party components; preserve notices from `deps/opencv` when distributing.
- ONNX Runtime 1.20.1: MIT. https://github.com/microsoft/onnxruntime/tree/v1.20.1 . Preserve `ThirdPartyNotices.txt` from the downloaded SDK.
- SQLite 3.47.2 amalgamation: public domain. https://www.sqlite.org/copyright.html . Source included in development dependencies; statically compiled as C.
- YuNet 2023mar weights: MIT, Shiqi Yu. See `YuNet-MIT.txt`.
- InsightFace `buffalo_l/w600k_r50.onnx`: **non-commercial research use only**, separate from the MIT license of InsightFace code. See `InsightFace-upstream-README.md` (downloaded 2026-11-06), https://github.com/deepinsight/insightface#license and https://github.com/deepinsight/insightface/tree/master/model_zoo . This project's university research scope is the intended use; do not treat these weights as unrestricted commercial assets.
- Microsoft Visual C++ runtime DLLs: Microsoft redistributable components, subject to their original redistribution terms. https://learn.microsoft.com/cpp/windows/redistributing-visual-cpp-files . They are not covered by Qt/OpenCV licenses.

The application sources do not import or execute Python. Optional dependency installation uses `aqtinstall` as a development utility; it is not part of the delivered executable.
