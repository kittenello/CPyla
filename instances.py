from concurrent.futures import ThreadPoolExecutor, as_completed
from contextvars import ContextVar
from copy import deepcopy
from types import SimpleNamespace
import re
import threading

serial = ContextVar("serial", default="")
profile = ContextVar("profile", default="")


def run_group(run, devices, discord, queue, stop, control):
    if not devices:
        return run(discord, queue, stop, control)
    if not isinstance(devices, list) or not all(isinstance(s, str) and re.fullmatch(r"[a-zA-Z0-9._:-]+", s) for s in devices):
        raise ValueError("devices must be an array of adb serials")
    if len(set(devices)) != len(devices):
        raise ValueError("duplicate adb serial")
    cancelled = threading.Event()

    class Stop:
        def is_set(self):
            return cancelled.is_set() or bool(stop and stop.is_set())

    def worker(index, device):
        token = serial.set(device)
        key = profile.set(device.encode().hex() if index else "")
        try:
            bot = discord if not index else SimpleNamespace(set_window_controller=lambda wc: None)
            run(bot, deepcopy(queue), Stop(), control)
        except SystemExit as error:
            if error.code:
                raise RuntimeError(f"{device} stopped with code {error.code}") from error
        finally:
            serial.reset(token)
            profile.reset(key)

    with ThreadPoolExecutor(max_workers=len(devices), thread_name_prefix="pyla-device") as pool:
        futures = [pool.submit(worker, i, s) for i, s in enumerate(devices)]
        try:
            for future in as_completed(futures):
                future.result()
        finally:
            cancelled.set()
