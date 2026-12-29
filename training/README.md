# обучение детектора бойцов

для обучения нужны игровые кадры с рамками объектов и одной точкой на земле под каждым объектом. штатный `mainInGameModel.onnx` используется для сравнения. если есть исходный `best.pt` от той же модели, передайте его через `--weights` и продолжите обучение с этих весов. без этого файла скрипт начинает с общих весов yolo26-pose.

## данные

разложите кадры по `images/train`, `images/val`, `images/test`, а соответствующие метки — по `labels/train`, `labels/val`, `labels/test` с теми же именами и расширением `.txt`. на кадр без объектов создайте пустой файл. распределяйте по выборкам целые записи боёв, чтобы соседние кадры одного боя не попали одновременно в обучение и проверку.

формат строки метки — `класс центр_x центр_y ширина высота точка_x точка_y видимость`. координаты и размеры делятся на ширину и высоту кадра. видимость точки — 2 для видимой, 1 для закрытой с известными координатами, 0 для отсутствующей метки. рамка и положение точки описаны в [метаданных штатной модели](../models/mainInGameModel.json).

создайте `data.yaml` для датасета и укажите абсолютный путь к его папке.

```yaml
path: C:/datasets/cpyla-entities
train: images/train
val: images/val
test: images/test
kpt_shape: [1, 3]
flip_idx: [0]
names:
  0: player
  1: teammate
  2: enemy
  3: teammate_spawnable
  4: enemy_spawnable
  5: ignored_spawnable
```

## запуск

пример настройки окружения на cpu. для обучения с cuda установите сборку [pytorch с поддержкой cuda](https://pytorch.org/get-started/locally/) вместо первой команды установки.

```powershell
python -m venv .venv
.venv/Scripts/python -m pip install torch torchvision --index-url https://download.pytorch.org/whl/cpu
.venv/Scripts/python -m pip install ultralytics==8.4.265 onnx onnxruntime
.venv/Scripts/python training/entities.py train C:/datasets/cpyla-entities/data.yaml
.venv/Scripts/python training/entities.py train C:/datasets/cpyla-entities/data.yaml --weights yolo26s-pose.pt
.venv/Scripts/python training/entities.py compare C:/datasets/cpyla-entities/data.yaml build/entity-training/yolo26n-pose/weights/best.onnx build/entity-training/yolo26s-pose/weights/best.onnx
```

скрипт проверяет, что экспорт совпадает с форматом штатной модели. сравнение использует одну тестовую выборку и считает пропуски, ложные срабатывания и ошибку видимой наземной точки на совпавших объектах. порог детекции по умолчанию совпадает со штатным значением 0.55. время в отчёте относится к одному детектору. для замера всего зрения используйте `cpyla-engine.exe --benchmark` на нужном устройстве.

для сравнения через directml используйте отдельное окружение с пакетом `onnxruntime-directml` вместо `onnxruntime` и добавьте `--device directml` к команде `compare`. устанавливайте новые веса в приложение после сравнения на нужных cpu и gpu.
