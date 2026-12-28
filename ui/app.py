"""Loopback HTTP adapter for CPyla. All mutable gameplay state belongs to the engine."""
import hmac
import json
import os
import secrets
import sys
import threading
from http.client import HTTPConnection
from pathlib import Path
from flask import Flask, request, jsonify, render_template, send_from_directory, abort
from werkzeug.serving import make_server

ROOT = Path(__file__).resolve().parents[1]
CHANNEL = Path(sys.argv[1])
TOKEN = secrets.token_hex(32)
app = Flask(__name__, template_folder=str(ROOT / "templates"), static_folder=str(ROOT / "static"))
app.config.update(MAX_CONTENT_LENGTH=2 * 1024 * 1024, DEBUG=False)

@app.before_request
def protect():
    if request.host != f"127.0.0.1:{server.server_port}":
        return jsonify(ok=False, code="INVALID_LOCAL_HOST", message="Invalid host"), 403
    if request.path.startswith("/api/") and not request.path.startswith("/api/assets/"):
        if not hmac.compare_digest(request.headers.get("X-Pyla-UI-Token", ""), TOKEN):
            return jsonify(ok=False, code="INVALID_UI_SESSION", message="Reload this page."), 403
        if request.headers.get("Origin", "http://" + request.host) != "http://" + request.host:
            return jsonify(ok=False, code="INVALID_UI_ORIGIN", message="Invalid origin"), 403

@app.after_request
def secure(response):
    response.headers.update({"X-Content-Type-Options": "nosniff", "X-Frame-Options": "DENY",
                            "Referrer-Policy": "no-referrer", "Cache-Control": "no-store"})
    return response

@app.get("/")
def index():
    return render_template("index.html", ui_api_token=TOKEN)

@app.get("/health")
def health():
    return "CPyla-1"

@app.get("/api/assets/<kind>/<path:name>")
def asset(kind, name):
    if any(x in name for x in ("..", ":", "\\", "\0")):
        abort(404)
    if kind == "brawlers" and "/" not in name:
        for folder in ("brawler_icons", "brawler_icons2"):
            base = ROOT / "api" / "assets" / folder
            if (base / (name + ".png")).is_file():
                return send_from_directory(base, name + ".png")
    if kind == "support" and name.lower().endswith((".png", ".svg", ".ico", ".webp")):
        return send_from_directory(ROOT / "images", name)
    abort(404)

@app.route("/api/<path:route>", methods=["GET", "POST", "PUT", "DELETE"])
def proxy(route):
    if route.startswith("assets/"):
        abort(404)
    if "file" in request.files:
        upload = request.files["file"]
        try:
            body = {"filename": upload.filename, "content": upload.read().decode("utf-8-sig")}
        except UnicodeDecodeError:
            return jsonify(ok=False, message="Expected UTF-8"), 400
    elif request.data:
        body = request.get_json(silent=True)
        if not isinstance(body, dict):
            return jsonify(ok=False, message="Expected JSON object"), 400
    else:
        body = {}
    closing = route == "exit" and request.method == "POST"
    req = {"v": 1, "id": request.headers.get("X-Request-ID") or secrets.token_hex(16),
           "method": request.method, "path": "shutdown" if closing else request.path,
           "device": request.headers.get("X-Device", "default"), "query": request.args.to_dict(), "body": body}
    try:
        ep = json.loads((CHANNEL / "engine.json").read_text(encoding="utf-8"))
        conn = HTTPConnection("127.0.0.1", ep["port"], timeout=10)
        try:
            conn.request("POST", "/v1", json.dumps(req, ensure_ascii=False).encode(),
                         {"X-CPyla-Key": ep["key"], "Content-Type": "application/json"})
            response = json.loads(conn.getresponse().read())
        finally:
            conn.close()
        if response["id"] != req["id"] or response["v"] != 1:
            raise ValueError()
        result = response["result"]
    except Exception:
        return jsonify(ok=False, code="ENGINE_UNAVAILABLE", message="Engine unavailable. Restart CPyla.exe."), 503
    if closing:
        threading.Thread(target=server.shutdown, daemon=True).start()
    status = result.pop("_status", 200)
    return jsonify(result), status

if __name__ == "__main__":
    server = make_server("127.0.0.1", 0, app, threaded=True)
    file = CHANNEL / "ui.json"
    temp = file.with_suffix(".tmp")
    temp.write_text(json.dumps({"port": server.server_port, "pid": os.getpid()}), encoding="utf-8")
    temp.replace(file)
    try:
        server.serve_forever()
    finally:
        server.server_close()
        file.unlink(missing_ok=True)

