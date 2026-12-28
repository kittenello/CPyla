import main
import cv2
import numpy as np
from pathlib import Path
import detect
import cpyla_native as core
from webui import create_app
import sys
import os
import av
from scrcpy.core import create_decoder

decoder, hw = create_decoder()
encoder = av.CodecContext.create("libx264", "w")
encoder.width,encoder.height,encoder.pix_fmt = 320,192,"yuv420p"
encoder.options = {"tune":"zerolatency","preset":"ultrafast"}
count = 0
for i in range(10):
    for packet in encoder.encode(av.VideoFrame.from_ndarray(np.full((192,320,3), i*20, dtype=np.uint8), format="rgb24")):
        for unit in decoder.parse(bytes(packet)):
            for frame in decoder.decode(unit):
                assert frame.to_ndarray(format="rgb24").shape == (192,320,3)
                count += 1
assert count > 0
print("NVDEC" if hw else "CPU",count,"frames")
os.environ["CPYLA_UI_TEST"]="1"
assert core.dashboard(lambda name: "test") == 0

assert core.intercept([100,0],[0,0],500,.05)==[100,0]
assert core.intercept([100,0],[0,100],500,.05)[1]>25
assert core.route([100,100],[50,0],10,[],200,200)==[50,0]
assert abs(core.route([100,100],[50,0],10,[[118,85,124,115]],200,200)[1])>1
import threading
joy = core.Joystick()
seen = []
ready = threading.Event()
proceed = threading.Event()
latest = threading.Event()
def send(x,y):
    seen.append(x)
    ready.set()
    proceed.wait(2)
    if x==3:
        latest.set()
worker = threading.Thread(target=joy.run,args=(send,),daemon=True)
worker.start()
joy.move(1,1)
assert ready.wait(2)
joy.move(2,2)
joy.move(3,3)
proceed.set()
assert latest.wait(2)
joy.cancel(True)
worker.join(2)
assert not worker.is_alive() and seen==[1,3]
from instances import serial, profile, run_group
from types import SimpleNamespace
from unittest.mock import patch
from window_controller import discover_device
barrier = threading.Barrier(2)
group = {}
def test_instance(bot,queue,stop,control):
    barrier.wait(3)
    queue.append(serial.get())
    group[serial.get()] = (queue, profile.get())
with patch("window_controller.online_devices",return_value=[SimpleNamespace(serial="b"),SimpleNamespace(serial="a")]):
    assert discover_device(selected="a").serial=="a"
    run_group(test_instance,["a","b"],None,[],None,None)
assert group=={"a":(["a"],""),"b":(["b"],"62")}
print("motion and instances ok")
for file in Path("playstyles").glob("*.pyla"):
    compile(file.read_text(encoding="utf-8-sig"), str(file), "exec")
app = create_app(main.pyla_main, start_discord_bot=False)
with app.test_client() as client:
    assert client.get("/").status_code == 200
    assert client.get("/api/assets/brawlers/shelly").status_code == 200
    for route in ["queue","runtime/status"]:
        response = client.get("/api/"+route, headers={"X-Pyla-UI-Token": app.config["UI_API_TOKEN"]})
        assert response.status_code == 200, response.data
print("dashboard and playstyles ok")
frame = np.zeros((720,1280,3), np.uint8)
if len(sys.argv)>1:
    frame = cv2.cvtColor(cv2.imread(sys.argv[1]), cv2.COLOR_BGR2RGB)
for name in ["mainInGameModel","tileDetector","PylaGamemodeElementsDetectorV1"]:
    model = detect.Detect("models/"+name+".onnx")
    print(name,model.device,model.classes,type(model.model).__name__)
    if os.getenv("CPYLA_ORT","native") == "native":
        assert isinstance(model.model,core.Session)
    peer = detect.Detect("models/"+name+".onnx")
    assert peer.model is model.model
    data = model.detect_objects(frame,.5)
    buf,w,h = model.preprocess_image(frame)
    outputs = model.model.run(None,{model.input_name:buf})
    def decode():
        return np.array([row for group in model.postprocess(outputs,frame.shape[:2],(w,h),.5) for row in group])
    detect.native = None
    original = decode()
    detect.native = core
    result = decode()
    assert np.allclose(original,result,atol=.001), (original,result)
    print("detections", {k:len(v) for k,v in data.items()})
    if model.semantic:
        labels = np.zeros((1,480,832),np.uint8)
        labels[:,80:160,120:300]=1
        labels[:,190:215,300:340]=4
        labels[:,50:52,30:32]=1
        outputs[model.semantic_outputs["class_ids"]]=labels
        outputs[model.semantic_outputs["confidence"]]=np.ones_like(labels,dtype=np.float32)
        detect.native = None
        original=decode()
        detect.native=core
        assert len(original) and np.allclose(original,decode(),atol=.001)
sample=np.zeros((1,11,4),np.float32)
sample[0,:4,:]=np.array([100,100,20,20])[:,None]
sample[0,4,:2]=[.8,.9]
sample[0,5,2]=.75
assert len(core.pose(sample,4,3,.5,False))==2
if len(sys.argv)>1:
    from play import Play
    from types import SimpleNamespace
    from unittest.mock import Mock
    from utils import load_pyla_script
    scale = frame.shape[1]/1920
    device = SimpleNamespace(scale_factor=scale,width_ratio=scale,height_ratio=frame.shape[0]/1080,
                             move=Mock(),release_movement=Mock(),press=Mock(),swipe=Mock(),
                             width=frame.shape[1],height=frame.shape[0])
    state = SimpleNamespace(get_latest_state=lambda:"match",Stage_manager=SimpleNamespace(playstyle_info={}))
    session = Play("models/mainInGameModel.onnx","models/tileDetector.onnx",device,load_pyla_script("default_up.pyla")[1])
    session.current_brawler="shelly"
    for i in range(3):
        session.main(frame,"shelly",state)
    assert session.context["player_data"]
    assert session.context["game_objects"].get("ball")
    assert device.move.called or device.release_movement.called
    session.context["player_data"] = [100,100,150,180]
    session.previous_targets = [(147.,0.)]
    session.previous_at = session.observed_at - .05
    session.target = [250,100,300,180]
    session.attack()
    assert device.swipe.called
    print("simulated input", device.move.call_count, device.press.call_count, device.swipe.call_count)
print("CPyla self-test passed")
