# 모델 계약과 교체 방법

## 선정 모델

ArcFace: InsightFace의 공식 v0.7 릴리스 `buffalo_l.zip` 중 `w600k_r50.onnx` (ResNet50@WebFace600K)를 사용합니다. ONNX Runtime CPU provider만 사용하며 GPU가 필요하지 않습니다.

- 출처: https://github.com/deepinsight/insightface/releases/tag/v0.7
- 모델 설명: https://github.com/deepinsight/insightface/tree/master/model_zoo
- 가중치 조건: 비상업적 연구용. InsightFace 코드의 MIT 라이선스를 모델에 그대로 적용하면 안 됩니다.
- 확인한 구현: https://github.com/deepinsight/insightface/blob/master/python-package/insightface/model_zoo/arcface_onnx.py
- 정렬 기준점: https://github.com/deepinsight/insightface/blob/master/python-package/insightface/utils/face_align.py
- SHA-256: `4c06341c33c2ca1f86781dab0e829f88ad5b64be9fba56e56bc9ebdefc619e43`
- 입력: float32 `[1,3,112,112]`, NCHW, RGB. OpenCV BGR 이미지에서 RGB로 교환한 뒤 `(pixel - 127.5)/127.5`를 적용합니다.
- 출력: float32 `[1,512]`, 추출 후 L2 정규화. NaN·Inf·영벡터·차원 불일치는 실패입니다.
- CPU 속도: 이 PC에서 직접 측정한 값은 `validation/model-probe.json`. 보편적인 속도나 정확도로 간주하지 않습니다. 합성 텐서 반복 벤치마크와 실제 이미지 추론 시간을 따로 표시합니다.

YuNet: OpenCV Zoo `face_detection_yunet_2023mar.onnx` float32 모델. MIT, Shiqi Yu.

- 출처: https://github.com/opencv/opencv_zoo/tree/main/models/face_detection_yunet
- SHA-256: `8f2383e4dd3cfbb4553ea8718107fc0423210dc964f9f4280604804ed2552fa4`
- OpenCV 4.10 `FaceDetectorYN` CPU로 실제 프레임 해상도를 설정합니다.
- 랜드마크 순서는 피사체 오른눈(화면 왼쪽), 왼눈, 코, 오른 입꼬리(화면 왼쪽), 왼 입꼬리입니다.

## 정렬

112×112 목적 좌표는 `(38.2946,51.6963)`, `(73.5318,51.5014)`, `(56.0252,71.7366)`, `(41.5493,92.3655)`, `(70.7299,92.2041)`입니다. 5점 전체에 대한 최소제곱 similarity transform(회전·균일 배율·이동)을 구합니다. 정렬 잔차와 배율이 비정상이면 추론하지 않습니다.

입력 모델의 SHA-256을 고정하여 이름만 같은 다른 가중치를 잘못된 전처리에 넣지 않습니다. 파일이 없거나 해시/텐서 계약이 다르면 오류를 표시하고 작업을 종료합니다. 가짜 결과나 다른 모델로의 자동 대체는 없습니다.

## 모델 교체

1. 새 모델의 출처·가중치 라이선스·색상·정규화·차원·정렬 기준을 검증합니다.
2. `FaceRecognizer`/`FaceAligner` 어댑터와 `models/manifest.json`을 함께 수정합니다. 해시 검사만 삭제하지 마세요.
3. 실제 ONNX 텐서 형식과 CPU 추론을 검증하고 속도를 측정합니다.
4. 새 SHA로 등록 데이터를 다시 수집합니다. 기존 모델 특징은 비교에 섞지 않습니다.
5. 동일한 분리된 calibration/test 절차로 임계값을 새로 정합니다.

Yaw/Pitch의 정확도와 PAD는 ArcFace 임베딩과 별개입니다. 5점 PnP의 각도를 정답 라벨로 재사용하지 마세요.
