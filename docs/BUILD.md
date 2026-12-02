# 의존성 준비와 재현

메인 프로그램과 모든 얼굴 처리·저장·GUI는 C++17입니다. 아래 Python 명령은 Qt/CMake 배포 파일을 준비하는 개발 도구용이며 실행 파일에는 Python 의존성이 없습니다. Qt 공식 설치 프로그램과 별도 CMake 설치를 사용해도 됩니다.

## 필요한 폴더

```text
deps/
  Qt/6.8.3/msvc2022_64/
  opencv/build/
  onnxruntime-win-x64-1.20.1/{include,lib}/
  sqlite-amalgamation-3470200/{sqlite3.c,sqlite3.h}
  build-tools/cmake/data/bin/cmake.exe
models/
  face_detection_yunet_2023mar.onnx
  w600k_r50.onnx
```

## 다운로드 출처

- OpenCV: https://github.com/opencv/opencv/releases/download/4.10.0/opencv-4.10.0-windows.exe . 7-Zip 자동 압축 해제 파일을 `deps`에 풀면 `deps/opencv`가 됩니다.
- ONNX Runtime: https://github.com/microsoft/onnxruntime/releases/download/v1.20.1/onnxruntime-win-x64-1.20.1.zip . `deps`에 압축 해제합니다.
- SQLite: https://www.sqlite.org/2024/sqlite-amalgamation-3470200.zip . `deps`에 압축 해제합니다.
- YuNet: https://media.githubusercontent.com/media/opencv/opencv_zoo/main/models/face_detection_yunet/face_detection_yunet_2023mar.onnx
- ArcFace: https://github.com/deepinsight/insightface/releases/download/v0.7/buffalo_l.zip . 이 중 `w600k_r50.onnx`만 `models`에 복사합니다. 다른 파일은 필요 없습니다. 모델 조건은 `MODELS.md`를 읽으세요.
- Qt: https://download.qt.io/archive/qt/6.8/6.8.3/ . MSVC2022 64비트 QtBase/Widgets를 사용합니다.

사용한 개발 도구 준비 예:

```powershell
python -m pip install --target deps/build-tools aqtinstall==3.3.0 cmake==4.4.4 ninja==1.13.2
$env:PYTHONPATH = (Resolve-Path deps/build-tools).Path
python -m aqt install-qt windows desktop 6.8.3 win64_msvc2022_64 --archives qtbase -O deps/Qt
```

Visual Studio에 Desktop development with C++와 Windows SDK가 필요합니다. VS2022에서는 CMake 3.24 이상, 현재 VS2026 generator에는 이를 지원하는 최신 CMake를 사용하세요.

직접 구성할 때:

```powershell
cmake -S . -B build -G "Visual Studio 17 2022" -A x64 `
  -DCMAKE_PREFIX_PATH="C:/Qt/6.8.3/msvc2022_64" `
  -DOpenCV_DIR="C:/opencv/build/x64/vc16/lib" `
  -DONNXRUNTIME_ROOT="C:/sdk/onnxruntime-win-x64-1.20.1" `
  -DSQLITE_ROOT="C:/sdk/sqlite-amalgamation-3470200"
cmake --build build --config Release
```

VS2026에서 OpenCV 4.10의 최상위 `build/OpenCVConfig.cmake`는 새 compiler runtime 이름을 인식하지 못했습니다. 그 아래 `build/x64/vc16/lib`를 명시하여 해결했습니다. OpenCV 4.10 라이브러리로 실제 링크·실행을 검증했습니다.

Qt 배포 경고 중 번역 파일, Vulkan 헤더, DX compiler 누락은 이 Widgets/CPU 렌더링 실행 경로에서 필수가 아닙니다. 실제 GUI smoke test로 실행을 확인했습니다. VC 런타임은 `package.ps1`에서 설치된 desktop x64 재배포 DLL을 복사합니다. 다른 PC에서 패키징할 때에는 해당 MSVC 런타임 또는 공식 VC Redistributable을 준비하세요.

## 검증 명령

```powershell
build/Release/face_tests.exe
build/Release/face_probe.exe --models models --image path/to/consented-test-image.jpg
build/Release/face_probe.exe --models models --image path/to/test-fixture.jpg --db-roundtrip
build/Release/face_probe.exe --models models --camera 0
build/Release/face_worker_probe.exe --models models
build/Release/FaceSecurity.exe --models models --smoke docs/validation/ui.png
```

`--db-roundtrip`은 같은 이미지 특징 10개를 임시 DB에 넣었다가 같은 이미지를 비교하는 직렬화 검증입니다. 독립 인식 정확도 시험이 아니며, 임시 DB는 종료 시 삭제됩니다. `face_worker_probe`는 빈 등록 DB로 실제 카메라·스레드·GUI 패킷·인식 보류 동작을 검사합니다. 영상/얼굴 이미지를 저장하지 않습니다.

`--smoke`는 실제 추론을 하지 않는 UI 검증 경로입니다. 임시 DB와 빈 화면을 사용하며 사용자 DB를 변경하지 않습니다. 가짜 인원이나 FPS/정확도는 표시하지 않습니다. 일반 실행은 시작 시 모델을 검증합니다.

배포할 때는 `dist/FaceSecurity` 폴더 전체와 소스·빌드 문서, 제3자 라이선스를 함께 전달하세요. `.onnx` 파일과 모든 DLL을 보존해야 오프라인에서 실행됩니다.
