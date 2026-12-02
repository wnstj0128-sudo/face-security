# FaceSecurity v0.2.3 UI·방향별 등록 변경 보고서

2026-11-17. 기존 프로젝트를 수정했다. Dark Gray + Orange, JetBrains Mono/Pretendard, C++17/Qt6/OpenCV/YuNet/ArcFace/SQLite를 유지한다.

## 확인한 기존 구조와 변경

- MainWindow의 MonitoringPage는 DB 이벤트 최근30개와 미검토 이벤트 선택 패널을 표시했다. 두 UI를 제거하고 현재 FramePacket.faces의 양수 trackId별 항목만 표시한다. 이전 프레임에서 사라진 ID는 제거하며 dormant 트랙이나 DB 이벤트는 인원 수에 포함하지 않는다. 수치는 같은 현재 목록에서 계산한다. 같은 ID의 셀은 갱신하며 리스트만 스크롤한다. 화면에는 가장 최근 AI 처리 프레임이 반영되므로 영상 FPS와 인식 처리 FPS의 차이가 있다.
- 이전 이름은 동일한 현재 추적에서 실제 Registered로 표시했던 값만 기억한다. RECHECKING에서 인증 아님을 표시하며, 새 Top-1 후보의 이름을 이전 신원으로 오인 표시하지 않는다. 목록에서 사라지거나 다른 상태가 되면 기억을 지운다.
- 카메라는 전체 중앙 높이를 사용한다. 하단 기록 없음, 오른쪽 SYSTEM STATUS/현재 인원 목록, 한글 상태·색상 구분·종횡비 보존. 헤더 CV LAB/version 텍스트만 제거했다. 코드 버전은0.2.3이다.
- 수동 검토는 감지 기록 화면의 선택 기록 처리 완료로 이동했다. 전체 이력·상세·검색·CSV는 유지한다. 원본 이미지 디스크 저장을 추가하지 않았다.
- 사용자 삭제 버튼은 기존에 존재했다. 이름이 포함된 취소 기본값 확인창과 명시적 트랜잭션을 보강했다. face_embeddings ON DELETE CASCADE, detection_events.user_id ON DELETE SET NULL을 유지한다. LIVE gallery를 재로드하고 이전 revision의 화면 패킷은 인증 상태로 표시하지 않는다.
- 감지 기록은 개별/다중 선택(ExtendedSelection, Ctrl/Shift)/전체 삭제를 추가했다. 모두 확인창 후 실행하며 전체 삭제는 필터와 무관하다. BEGIN IMMEDIATE/COMMIT/ROLLBACK, 검토 이력 CASCADE를 사용하고 사용자/특징/추적 상태를 바꾸지 않는다.
- saveEvent의 INSERT/조회/UPDATE를 한 트랜잭션으로 묶었다. 이미 event_id가 있는 트랙은 삭제 뒤에도 UPDATE만 시도하며 id를0으로 돌리거나 재삽입하지 않는다. WHERE에 event_id뿐 아니라 session_id/track_id를 함께 사용하여 SQLite가 삭제된 ROWID를 새 이벤트에 재사용해도 늦은 갱신이 다른 행을 손상시키지 못하도록 했다. 삭제된 user_id의 늦은 기록은 SELECT 하위질의로 NULL 처리해 FK 실패를 방지한다. 새 추적 대상은 정상적으로 새 이벤트를 생성한다.
- DB 스키마 변경은 없다. 작업 전 SQLite 온라인 백업과 소스 ZIP을 backups에 보관했다.

## 얼굴 등록

기존 EnrollmentCollector는 3개마다 안내만 바꾸고 방향을 검사하지 않았다. 등록 전용 EnrollmentDirection과 단계별 검사로 변경했다. LIVE의 Vision/Tracking 모델과 안정화 알고리즘은 수정하지 않았다.

| 단계 | 수량 | 방향 조건(실험용 PnP 추정) |
|---|---:|---|
| 정면 | 5 | 절대 yaw≤8°, pitch≤7° |
| 본인의 왼쪽 | 3 | 정면 평균 대비 yaw -32~-12°, pitch 변화≤12° |
| 본인의 오른쪽 | 3 | 정면 평균 대비 yaw 12~32°, pitch 변화≤12° |
| 위 | 2 | 정면 평균 대비 pitch -23~-8°, yaw 변화≤10° |
| 아래 | 2 | 정면 평균 대비 pitch 8~23°, yaw 변화≤10° |

공통 roll≤18°. 안내만 변경하지 않고 실제 랜드마크로 얻은 근사 방향을 검사한다. EPNP 초기 해→ITERATIVE 보정, 일반 3D 기준5점, 지정 내부행렬 또는 영상너비 근사 초점, 무왜곡 가정이다. 눈간격24px 이상, 재투영 RMS/눈간격≤0.06 및 최대오차/눈간격≤0.10, 회전·기하 유효성 검사, 미보정 초점0.8/1.2배 시 각도변화≤5°를 요구한다. 이 신뢰도 검사는 기하적 일관성 검사이며 실제 각도 정확도의 통계적 보증이 아니다.

유효한 방향 관측3회 이상/0.3초 이상을 요구하고 관측 간격이0.75초를 초과하면 안정화를 다시 시작한다. 샘플 간격0.8초, 기존 품질/정렬/512차원 유효성/이미지 차이/임베딩 중복 방지를 유지한다. 정면 평균은 뒤 단계의 개인별 기준으로 사용한다. 최소 수량을 채워야 다음 단계로 이동하고 정확히15개 이후 저장한다. 후보마다 기존 공통 ArcFace 추론을 수행해 유효성과 중복·동일인 연속성을 검사하며, DB 등록은 전체15개 후 원자적으로 수행한다.

현재 영상은 비미러이고 안내는 사용자 본인의 좌우다. 추정기에는 반전된 입력을 원상복구하는 옵션과 합성 검사가 있지만 실제 카메라 파이프라인은 반전하지 않는다. 5점 PnP의 일반 얼굴 형상과 실제 사람의 차이, 왜곡, 원거리, 가림 때문에 정상 얼굴도 보류될 수 있다. 잘못된 방향을 억지로 통과시키는 폴백은 없다. 실제 사람 완주·좌우 의미 확인과 기준 보정이 다음 우선 과제다.

USER INFORMATION에는 이름/등록 버튼/진행 중 취소 버튼만 배치했다. 동의는 시작 시 별도 확인창으로 유지한다. 방향/단계/전체 진행률/카메라·품질/LIVE 상태는 카메라 영역에 표시한다. 얼굴3초 상실 또는 특징 연속성 실패 시 전체 임시 수집 초기화 정책은 유지했다. 취소·실패는 불완전 사용자를 만들지 않는다. 저장 후 새 프레임 확인 취소는 이미 완성 저장된15개를 삭제하지 않는다.

## 버튼 포커스

QProxyStyle에서 QPushButton의 PE_FrameFocusRect만 생략하여 텍스트 안쪽 점선을 제거한다. QApplication 이벤트 필터가 마우스/키보드 포커스 원인을 구분하고 keyboardFocus 속성으로 Tab/Backtab/단축키의 Orange 외곽선을 유지한다. StrongFocus와 Enter/Space, Hover/Pressed/Disabled를 유지한다. 체크박스·입력 필드·테이블의 포커스는 무조건 제거하지 않는다.

구현 참고: [Qt6.8 QProxyStyle](https://doc.qt.io/qt-6.8/qproxystyle.html), [OpenCV PnP 좌표·추정 설명](https://docs.opencv.org/4.x/d5/d1f/calib3d_solvePnP.html).

## 빌드·시험과 한계

- CMake 구성, MSVC19.51 Release 컴파일, CTest7/7 통과. 현재 PC는 Visual Studio2026; VS2022 별도 실행은 미검증.
- 기존 핵심179검사(46+47+50+36) 통과. 기존 등록 fixture를 방향별 3D투영 입력으로 바꿨으며 원래 품질 검사 fixture는 별도 유지했다.
- 신규 workflow76검사: 다섯 방향 및 잘못된 단계, 반전 좌우, 불량 랜드마크/과도회전,15개/단계수/중복/품질, 삭제/갤러리변경/재실행/FK/ROLLBACK/ROWID재사용 방어. 합성 기하·임시DB 시험이다.
- GUI50검사 통과: 기존 레이아웃 검사에 현재목록1/3/0명·추적 셀 재사용·RECHECKING·이력 분리·삭제 취소/선택/전체·사용자 삭제·최소 등록 UI·키보드/마우스 포커스·헤더 제거 등을 추가했다. 제거를 요청한 기존 패널/최근30행 검사는 현재 목록과 감지 기록으로 기대값을 변경했다. 기존 startup probe도 새 이력 화면의 수동 확인·행 갱신을 포함하여 통과했다.
- Qt offscreen 배율1/1.25/1.5/2 ×1280×800/1440×900/1920×1080 렌더링/50검사 통과. Windows 설정 자체를 네 배율로 변경한 시험은 아니다. 스크린샷의 합성 수치는 실제 인식 결과가 아니다.
- 실제 모델 고정 입력: 등록/LIVE 동일 전처리, 등록·삭제 후 캐시 반영, 기존 이벤트 안정화(INSERT1/경고1/1행), 실행 중 이벤트 삭제 후3초 이상 관측 및 종료에서도0행/추적유지/INSERT1/경고1 통과. 반복 Lenna 이미지와 합성/동일사진 gallery를 사용하여 실제 사람 정확도는 검증하지 않았다.
- 실제 웹캠 공유15초: open1, LIVE/등록 독립 시작·중지·취소, 얼굴96관측/임베딩92추출/품질거절4. 최대 카메라FPS30.57, 최대 처리주기FPS6.78(평균 아님). 실제 참가자의 정답 ID를 수집하지 않아 본인 인식 성공으로 주장하지 않는다. 방향별15개 실제 완주·회전·교차·FPIR/FNIR·장시간 감시는 미검증이다.
- 기존 운영DB: 작업 시작 시3명/37특징/159이벤트/7검토/설정1. 모든 테이블 내용 해시 동일, integrity_check=ok, foreign_key_check 오류0. 과거 보고2명/22개/155건으로 되돌리지 않았다. 모든 삭제 테스트는 격리 임시DB에서 수행했다. 설정 내용 전체 동일. 이번 작업 시작 시 기존 설정은 균형 최초0.65/유지0.58이며 자동 변경하지 않았다.

## 변경 파일

- src/MainWindow.h/.cpp: 현재 인원 UI, 이력 처리/삭제, 등록 최소 UI, 헤더, 입력·오류·revision 처리
- src/Enrollment.h/.cpp: 등록 전용 PnP 및 5/3/3/2/2 상태
- src/Worker.cpp: 등록 collector에 원본 프레임 크기·설정 전달, 저장 직전 취소 확인, 완료 안내
- src/Database.h/.cpp: 트랜잭션 삭제 및 지연 갱신 방어
- src/ui/Theme.cpp: 버튼 스타일/포커스 입력 구분
- src/Types.h, CMakeLists.txt: 버전0.2.3, 신규 test 및 증거 경로
- tests/enrollment_fixture.h, workflow_tests.cpp 신규; regression_tests.cpp, ui_layout_tests.cpp, ui_startup_probe.cpp, gallery_worker_probe.cpp 갱신
- scripts/build.ps1: 접근 불가한 기존 로컬 build-tools 대신 설치된 VS CMake/CTest 폴백; package.ps1: validation-v6 동봉
- README/TEST_REPORT/NEXT_STEPS 및 본 보고서

Vision.cpp, Tracking.cpp/.h, FrameProvider.cpp, Calibration.cpp, Evaluation.cpp는 전후 해시 동일하다. 데이터/소스 보존 결과는 validation-v6/preservation-after.json에 기록했다.

## 실행·증거

EXE: `dist/FaceSecurity/FaceSecurity.exe`. DLL/platforms/models/fonts/licenses가 포함된 폴더 전체를 유지한다. 운영DB는 `%LOCALAPPDATA%/CVLab/FaceSecurity/face-security.db`, 기본 모델은 EXE 옆 models다. 배포에 사용자DB/백업을 복사하지 않는다.

증거: `validation-v6/build.log`, `workflow.txt`, `ui-layout.json`, `ui-startup.json`, `scale-*.json`, `gallery-live.json`, `event-worker.json`, `delete-live-event.json`, `shared-camera.json`, `preservation-before/after.json`.
화면: `validation-v6/scale-1/page0-1280x800.png`, `page1-1280x800.png`, `page3-1280x800.png`. UI 시험값은 합성 표시되어 있다. 배포 UI smoke는 임시 빈 DB에서 실행하므로 기존 사용자 데이터 삭제를 의미하지 않는다.


## 최종 배포 확인

2026-11-17 사용자가 기존 FaceSecurity 종료를 확인한 후 배포 EXE를 교체했다. 이전 EXE는 `backups/FaceSecurity-before-v023.exe`에 보관했다. Release/배포 EXE 해시는 동일하다: `0427D5EC12209F8E5567B2E4B976407AAC7C538F9BB562DF7DB883071AE8C0B5`. 필수 Qt/OpenCV/ORT DLL, platform 플러그인, ONNX2개, 폰트/라이선스의 존재와 모델·폰트 원본 해시를 확인했다. 배포 폴더의 DB파일 수는0이다.

최종 EXE의 감시/등록/기록3개 페이지를 격리 임시DB smoke로 실행하여 모두 종료코드0과 실제 화면 저장을 확인했다. 파일은 validation-v6/deployed-page0.png, deployed-page1.png, deployed-page3.png. 이 빈 화면 시험은 운영DB를 사용하지 않으며 인식 정확도 시험이 아니다.

배포 후에도 운영DB 전체내용은 작업전과 동일하다(preservation-final.json): 사용자3명,특징37개,이벤트159개,검토7개,설정1개. 남은 실제 사람 방향완주·정답인식·교차·장시간 검증은 완료로 처리하지 않았다.
