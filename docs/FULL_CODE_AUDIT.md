# v0.2.6 코드 점검 범위 및 결과

2026-11-24. 프로젝트 소유 C++ 소스/헤더와 빌드·테스트 연결을 모듈별로 검토했습니다. 전체 코드에 오류가 없다는 증명이나 외부 라이브러리 내부 감사는 아닙니다. deps의 Qt/OpenCV/ONNX/SQLite 소스는 수정하지 않았습니다.

|모듈|검토/수정|확인 근거|
|---|---|---|
|Vision.h/cpp|모델 해시·112입력·RGB/정규화·정렬 유지; 품질 실패 덮어쓰기, 비정상점, ROI 추론 범위 개선|품질42검사 일부,실제 모델 고정입력|
|Enrollment.h/cpp|5점 PnP 신뢰도/좌우 부호 검토,레거시15개 코드는 유지|workflow76, multiview101|
|MultiViewEnrollment.h/cpp|구간 안내·1FPS 관측·ROI선택/보류/연속성·22개 원자적 저장|multiview101,quality/ROI|
|Types.h/cpp|원시/최종상태·측정값·진단 추가,잘못된JSON값 방어|core46,regression47,quality/ROI|
|Tracking.h/cpp|유예 만료→유지 검사의 순서 수정,장시간 품질부족,저속 관측|stability36,quality/ROI|
|FrameProvider.h/cpp|mutex밖 복사,같은sequence 복사 생략,첫프레임 유예,카메라 속성|regression47,실제 공유카메라|
|Worker.h/cpp|같은프레임 결과·긴 영상 라벨의 얼굴별 폭 제한·등록실패시카메라 유지·측정값·카메라/DB오류 분류|고정입력event1행,실제 공유카메라|
|Database.h/cpp|전체삭제 실패 롤백;기존스키마·트랜잭션·외래키·event UPSERT 유지|실패주입 수정 전/후,회귀/임시DB|
|Calibration.h/cpp|품질항목/카메라속성 보존;22개를 무조건비표준으로 분류하던15개상수 제거|calibration50,회귀|
|Evaluation.h/cpp|1:N 분모·검색실패 분리·Wilson·보정/시험 분리 검토;알고리즘 변경 없음|calibration50/core/회귀|
|MainWindow.h/cpp|동일프레임 표시·얼굴별원본크기·지속품질부족·진단2000블록 제한|GUI61,Qt scale1/1.5|
|CalibrationDialog.h/cpp|동의·세션분리·저장·취소·LIVE독립 검토;기능 유지|startup GUI/기존보정검사|
|ui/Theme.h/cpp|폰트대체·포커스·다크테마 유지|GUI폰트/한글/렌더 검사|
|main.cpp|모델/DB기본경로·접근제어·격리smoke 유지|Release 실제 실행|
|CMake/scripts|v0.2.6,quality_roi대상,새검사경로/문서포장 추가|Release+CTest9/9|

## 명시적 한계

- 단일프레임 같은입력·합성 좌표는 실제 얼굴/가림/사람교차의 정답 시험을 대신하지 않습니다.
- 카메라 드라이버의 read가 무기한 블록되면 종료 join이 지연될 가능성이 남습니다. 실제 분리/재연결 장시간 테스트 필요.
- 종료 이벤트 DB 저장 실패는 안내하지만 지속적 디스크 고장을 복구하는 영구 재시도 큐는 없습니다. 실패 시 종료 시각이 저장되지 않을 수 있습니다.
- 진단 값의 갱신은 실제 처리 주기에 따릅니다. 화면에는 결과와 같은 프레임을 표시하므로 영상의 표시FPS는AI처리 주기를 따릅니다.
- 현재 방향 추정은 일반5점 모형이며 전용가림/PAD모델이 없습니다. 실제 품질 임계값과 방향 통과 범위는 카메라/참여자 시험 필요.
- MSVC 빌드에서 기존 테스트의 변수 shadow/미사용 변수 경고와 windeployqt VCINSTALLDIR 탐지 경고가 남습니다. 컴파일 오류는 없고 VC 런타임은 배포 스크립트가 별도로 포함합니다.

신규 자동검사에는 다중실패보존,NaN,원본크기,ROI대상선택/교체,유예만료후재획득,5초품질부족,삭제트랜잭션실패가 포함됩니다. 기존 실패를 숨기기 위해 인식 임계값/품질 기준을 일괄 낮추지 않았습니다.
