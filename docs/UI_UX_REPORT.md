# FaceSecurity v0.2.2 UI/UX 개선 보고서

2026-11-09. v0.2.1의 처리 기능을 유지한 Qt6 Widgets 개선이다. 원본 증거는 `validation-v5/`에 있다.

## 화면과 구현

- **공통 테마:** `src/ui/Theme.h/.cpp`로 색상·폰트 역할·포커스·버튼·테이블·접근성 설명을 분리했다. Dark Gray + Orange를 유지하며 주요 동작/선택에 Orange, 등록/미등록/보류에 Green/Red/Yellow와 텍스트 기호를 함께 사용한다.
- **LIVE:** 좌우/상하 QSplitter로 카메라 약70%, 사이드 약30%, 기록 약25%의 초기 비율을 지정했다. 사용자가 경계를 움직일 수 있다. 이미지 종횡비를 유지하며 영상에 없는 FPS/얼굴을 생성하지 않는다. 고정된 6개 값 라벨을 갱신해 현재 검출·현재 등록·현재 미등록·재확인·카메라FPS·인식FPS를 구분한다. DB 등록 총인원은 별도 문구다. 추론 미실행은 대시로 표시한다.
- **수동 확인:** 하나의 활성 event_id당 목록 항목 하나와 선택된 이벤트 카드 하나를 유지한다. 카드에는 임시 미리보기, 최초/마지막 시각, 유사도·처리 상태와 상세/완료 버튼이 있다. 목록을 매번 비우지 않고 ID로 추가·갱신·제거한다. 첫 항목 선택, 선택 유지, 완료 후 활성 제거/DB 보존을 검사했다. 원본 얼굴 영구 저장 정책은 그대로다.
- **기록:** 시간/ID/지속시간에 Mono 폰트와 중앙 정렬, 38px 행, 열 너비 조절, 대비가 있는 선택색을 적용했다. 하단 최신30개를 유지하고 상태 필터와 이름·상태·이벤트 검색을 추가했다. 전체 기록 화면의 검색도 조회된 행에만 적용한다. CSV는 기존 날짜/상태 조회 결과를 내보내며 화면 내 텍스트 검색은 CSV 범위를 바꾸지 않는다.
- **등록:** 카메라와 사용자 정보 패널을 나누고 이름/동의→고정15개 수집→결과 순서로 안내한다. `09 / 15` 숫자를 ProgressBar 밖에 배치해 Orange와 글자 대비 문제를 피했다. 카메라·품질·LIVE 독립 실행 상태를 표시한다. 샘플 수 변경 컨트롤은 없다.
- **설정:** 기본 / 고급 / 보정·인식 진단 탭으로 나눴다. 기본에 편의·균형·엄격·사용자 지정 선택 버튼, 최초/유지 기준·재확인 요약, 미검증 문구, 복원과 저장을 둔다. 고급에는 기존 모든 임계값/품질/각도/추적 설정과 설명을 보존한다. 실제 설정 적용은 저장 버튼이며 기존0.9 값은 자동 변경하지 않는다.
- **사용자/평가:** 빈 사용자 안내, 위험 작업 강조와 기존 확인 절차를 유지했다. 기존 평가/보정 화면은 같은 글꼴·공통 스타일을 상속한다. 모델 계산과 평가 분모는 변경하지 않았다.

## 폰트와 배포

영문 로고, 숫자 카드, 시간/ID/지속시간, 임계값, 모델 경로, 진단에는 **JetBrains Mono 2.304**를 적용했다. 한글 본문/버튼에는 **Pretendard 1.3.9**를 사용한다. 각 Regular/Medium/SemiBold 공식 원본을 `assets/fonts/`에 보관하고 빌드·배포 EXE 옆 `fonts/`로 복사한다. 시스템 폰트를 설치하거나 사용자 폰트 설정을 변경하지 않는다.

대체 순서는 한글 Pretendard→Noto Sans KR→Malgun Gothic→Segoe UI, 기술 정보 JetBrains Mono→Consolas→Cascadia Mono이며 한글 가족을 함께 지정한다. 번들 파일이 없거나 읽히지 않아도 앱은 실행된다. Windows에서 번들 사용을 제외한 시험은 **Consolas + Noto Sans KR**로 실행/한글 글리프 검사를 통과했다. Noto까지 없는 다른 PC에서 Malgun Gothic으로 내려가는 경우는 코드에 구성했지만 별도 PC 시험은 하지 않았다.

두 폰트는 SIL OFL1.1 원문과 저작권을 함께 배포한다. 출처·파일 SHA-256은 `assets/fonts/manifest.json`, 배포에서는 `fonts/manifest.json`에 있다.

- JetBrains: https://github.com/JetBrains/JetBrainsMono/tree/v2.304 , `fonts/JetBrainsMono-OFL.txt`
- Pretendard: https://github.com/orioncactus/pretendard/tree/v1.3.9 , `fonts/Pretendard-LICENSE.txt`

## 접근성과 크기

기본 본문14px, 보조12px, 기술13px, 페이지 제목21px, 로고23px, 주요 수치20~26px를 Qt 논리 픽셀로 사용한다. 버튼 최소40px, 편집 컨트롤 최소36px, 포커스 테두리2px를 적용했다. 활성 버튼은 Enter/Space, 폼은 Tab으로 조작한다. 주요 컨트롤에 accessibleName/Description과 툴팁·폼 라벨 buddy를 지정했다. 실제 스크린리더 음성 낭독은 미검증이다.

- Alt+1~6: 감시/등록/사용자/기록/설정/평가 페이지
- Ctrl+M / Ctrl+Shift+M: 감시 시작/중지(버튼이 활성일 때)
- Ctrl+F: 감시 또는 기록 화면의 검색란

1280×800,1440×900,1920×1080의 Qt 화면과 1/1.25/1.5/2배 렌더링을 저장했다. **Windows 디스플레이 설정을 실제로 네 번 변경한 시험은 아니다.** Qt offscreen/QT_SCALE_FACTOR로 정확한 크기와 DPR을 시험했고, Windows 네이티브 창도 현재 모니터 배율에서 확인했다. 네이티브 큰 창은 모니터 작업영역에 의해 줄어들 수 있어 실제 크기는 JSON geometry에 기록한다. 800×500에서는 스크롤로 주요 화면에 접근할 수 있다.

카드 배경#20262D에서 기본/보조/상태 글자와 Orange 버튼의 어두운 글자 대비를 계산해 4.5:1 이상임을 검사했다. 모든 픽셀·모든 상태에 대한 WCAG 인증을 의미하지 않는다. 비활성 컨트롤과 장식 경계는 별도이며 스크린샷으로 주요 버튼 잘림과 여백을 확인했다.

## 테스트와 발견한 UI 오류

- 기존 **179개**(46+47+50+36) 통과. 기존 Qt GUI **7개** 유지.
- 신규 `ui_layout_tests.cpp` **32개** 통과. CTest에 새 레이아웃 시험과 기존 UI startup probe를 포함하여 **6/6 묶음** 통과.
- 폰트 가족/한글 글리프, 6개 페이지 이동, 이미지4:3 보존, 라벨 재사용, DB인원/검출인원 구분, 두FPS 분리, 이벤트ID 단일 표시, 필터/검색의 DB 비변경, 행 높이/시간 정렬,0.9 보존, 프리셋/사용자 지정, SQLite 및 새MainWindow 설정 복원,15고정,Tab/Space/Enter,접근성 이름,40px버튼,대비,3크기 렌더링,주요 버튼 잘림,작은 창 스크롤을 검사했다.
- 렌더링에서 발견한 1280×800 오른쪽 처리 버튼의 잘림을 카드 간격·미리보기·메타정보 정리로 해결했다.
- 빈 상태 placeholder 추가 후 첫 이벤트가 자동 선택되지 않는 회귀를 기존 GUI 검사로 발견했다. 기존 선택이 없으면 첫 활성 항목을 선택하도록 수정하고 해당 검사를 빌드 필수 검사에 포함했다.
- 실제 YuNet/ArcFace 고정 입력 Worker 시험: 트랙1/이벤트INSERT1/경고요청1/DB1행/등록 복귀. 반복 정적 입력과 합성 gallery이며 독립 인식 정확도 시험이 아니다.
- 실제 웹캠640×480 공유 시험: 카메라 open1, LIVE/등록 시작·중지·취소 교차 성공. 얼굴 검출0으로 참가자 정확도 검증에 사용하지 않았다. 시험 중 다른 모델 probe도 실행했으므로 속도 결과를 단독 성능 벤치마크로 보지 않는다.

## 기능·데이터 보존

`Worker.cpp`, `Tracking.cpp/.h`, `Vision.cpp`, `Database.cpp`, `Calibration.cpp`, `Evaluation.cpp`, `FrameProvider.cpp`, `Enrollment.cpp`는 작업 전후 SHA-256이 같다. `Types.h`에서는 앱 버전만0.2.2로 바꿨다. 정책·모델·특징 저장·카메라 공유 알고리즘은 그대로다.

SQLite 온라인 백업 후 모든 앱 테이블을 해시 비교했다. **사용자2명 / 특징22개 / 이벤트155개 / 검토7개 / 설정1개** 모두 내용 동일, integrity_check=ok. 이번에는 스키마 변경이 없다. 운영DB는 배포에 포함하지 않는다. 현재0.9 사용자 지정 설정을 포함한 recognition_settings 전체도 동일하다.

## 수정 파일

- 신규 `src/ui/Theme.h`, `src/ui/Theme.cpp`, `assets/fonts/*`, `tests/ui_layout_tests.cpp`
- 수정 `src/MainWindow.h/.cpp`, `src/Types.h`(버전만), `CMakeLists.txt`, `scripts/package.ps1`
- README, TEST_REPORT, NEXT_STEPS, 이 보고서와 `fonts/README.md` 추가/갱신
- 실행 파일: `dist/FaceSecurity/FaceSecurity.exe` v0.2.2. EXE만 분리하지 말고 DLL/플랫폼/모델/fonts가 포함된 폴더 전체를 유지한다.

## 실제 사람 시험과 남은 확인

정면 A, 좌우 B, 상하 C, 실제 미등록자 D, 회전 시 이벤트 E, 복수인원 F, 사람 교차 G, 장시간 H는 이번 사람 시험으로 완료하지 못했다. 실제 FPIR/FNIR/각도·거리 정확도도 측정 전이다. 이번 UI는 이 수치를 만들어 표시하지 않는다.

팀원은 새 프로그램에서 저장된 기준을 먼저 확인하고, 동의된 참여자를 대상으로 정면→회전→복귀를 촬영한다. 재확인 중 이전 이름은 인증이 아니다. 현재 트랙/이벤트 수와 실패 원인은 설정→보정·인식 진단에서 내보낸다. 미등록자와 교차 시험은 정답을 기록하고, 등록·보정·최종평가 촬영을 분리한다. 장시간 시험에서는 FPS/CPU/메모리와 경고·이벤트 증가, 재연결을 기록한다. 다른 PC/Windows 실제 DPI 전환·스크린리더는 후속 확인 항목이다.

## 화면 증거

변경 전: `validation-v5/before-monitoring.png`.
변경 후: `validation-v5/scale-1/page0-1280x800.png`, `page1-1280x800.png`, `page4-1280x800.png` 및 `settings-tab*`.
시험 화면의 숫자/이벤트에는 **UI 검사용 합성 데이터** 표시가 있으며 실제 인식 결과로 해석하지 않는다. 실제 배포 빈 화면은 `deployed-monitoring.png`에 별도 저장한다.


## 최종 배포 확인 (2026-11-09)

`dist/FaceSecurity/FaceSecurity.exe` v0.2.2 Release를 갱신했다. 빌드/배포 EXE SHA-256 일치, 필수 DLL과 Qt 플랫폼 플러그인, 두 ONNX 모델, 6개 폰트 및 라이선스의 존재/원본 해시를 확인했다. 배포 EXE를 임시 DB의 UI smoke 모드로 실행하여 종료 코드 0과 실제 화면 저장을 확인했다. 배포 폴더에는 SQLite DB를 포함하지 않았다. 사용자 DB는 기존 LocalAppData 경로를 그대로 사용한다.

증거: `validation-v5/release-manifest.json`, `deployed-smoke.json`, `deployed-monitoring.png`. smoke 화면은 독립 임시 DB의 빈 화면이며 기존 사용자 데이터가 지워졌다는 의미가 아니다. 이 실행은 얼굴 인식 정확도 검증이 아니다.
