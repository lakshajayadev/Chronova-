"""Chronova local Flask application. Run: python3 app.py"""

import base64
import binascii
from io import BytesIO
import os
from pathlib import Path

from flask import Flask, g, jsonify, render_template, request, send_file
from werkzeug.exceptions import HTTPException
from werkzeug.utils import secure_filename

from chronova.services.workspace import Problem, Workspace, decode_image, png_bytes, seed_demo
from chronova.storage.repository import Store

ROOT = Path(__file__).resolve().parent
TEXT_EXTENSIONS = {".txt", ".py", ".c", ".h", ".html", ".css", ".js", ".json", ".md"}


def create_app(database=None, seed=True):
    app = Flask(__name__)
    app.config.update(DATABASE=str(database or ROOT / "instance" / "chronova.sqlite3"),
                      MAX_CONTENT_LENGTH=24 * 1024 * 1024, JSON_SORT_KEYS=False,
                      TEMPLATES_AUTO_RELOAD=True, SEND_FILE_MAX_AGE_DEFAULT=0)
    store = Store(app.config["DATABASE"])
    if seed:
        seed_demo(Workspace(store))
    store.close()

    def workspace():
        if "store" not in g:
            g.store = Store(app.config["DATABASE"])
        return Workspace(g.store)

    @app.teardown_appcontext
    def close(_error):
        if "store" in g:
            g.store.close()

    @app.errorhandler(Problem)
    def problem(error):
        return jsonify(error=str(error)), error.status

    @app.errorhandler(HTTPException)
    def http_error(error):
        return jsonify(error=error.description), error.code

    @app.before_request
    def local_origin():
        # The prototype is local and has no accounts. Reject browser writes from
        # another origin rather than expose a localhost upload/save target.
        origin = request.headers.get("Origin")
        if request.method in ("POST", "PUT", "DELETE") and origin and origin != request.host_url.rstrip("/"):
            raise Problem("Cross-origin writes are not supported.", 403)

    def integer(value, label):
        if not isinstance(value, int) or isinstance(value, bool):
            raise Problem(f"{label} must be an integer.")
        return value

    def body():
        data = request.get_json()
        if not isinstance(data, dict):
            raise Problem("Expected a JSON object.")
        return data

    def message(data):
        value = data.get("message", "Saved changes")
        if not isinstance(value, str) or len(value) > 200:
            raise Problem("Version descriptions must contain at most 200 characters.")
        return value.strip() or "Saved changes"

    def draft_pixels(data):
        value = data.get("image")
        if not isinstance(value, str) or not value.startswith("data:image/png;base64,"):
            raise Problem("Provide a lossless PNG image.")
        try:
            return decode_image(base64.b64decode(value.split(",", 1)[1], validate=True))
        except (binascii.Error, ValueError) as error:
            if isinstance(error, Problem):
                raise
            raise Problem("Invalid PNG image data.") from error

    @app.get("/")
    def index():
        return render_template("workspace.html")

    @app.get("/api/files")
    def files():
        return jsonify(files=workspace().files())

    @app.post("/api/files")
    def upload():
        upload = request.files.get("file")
        if upload is None:
            raise Problem("Choose a file to upload.")
        name = secure_filename(upload.filename or "")
        extension = Path(name).suffix.lower()
        payload = upload.read()
        if extension in TEXT_EXTENSIONS:
            if len(payload) > 512 * 1024:
                raise Problem("Prototype text limit: 512 KiB.")
            try:
                content = payload.decode("utf-8")
            except UnicodeDecodeError as error:
                raise Problem("Text files must use UTF-8 encoding.") from error
            if "\x00" in content:
                raise Problem("Binary data is not supported in text files.")
            kind = "text"
        elif extension in {".png", ".jpg", ".jpeg", ".webp"}:
            content, kind = decode_image(payload, for_upload=True), "image"
        else:
            raise Problem("Upload JPG, PNG, WebP, or a supported text file.")
        result = workspace().create(name, kind, content, len(payload))
        if kind == "image":
            result["width"], result["height"] = content.shape[1], content.shape[0]
        return jsonify(result), 201

    @app.get("/api/files/<int:file_id>")
    def details(file_id):
        return jsonify(workspace().details(file_id))

    @app.get("/api/versions/<int:version_id>")
    def version(version_id):
        ws = workspace()
        version = ws.version(version_id)
        file = ws.file(version["file_id"])
        version["kind"] = file["kind"]
        if file["kind"] == "text":
            version["text"] = ws.content(version_id)
        else:
            node = ws.store.node(version["root"])
            version.update(width=node["width"], height=node["height"])
        return jsonify(version)

    @app.get("/api/versions/<int:version_id>/content")
    def content(version_id):
        ws = workspace()
        version = ws.version(version_id)
        file = ws.file(version["file_id"])
        value = ws.content(version_id)
        image = file["kind"] == "image"
        payload = png_bytes(value) if image else value.encode("utf-8")
        name = Path(file["name"]).stem + ".png" if image else file["name"]
        response = send_file(BytesIO(payload), mimetype="image/png" if image else "text/plain; charset=utf-8",
                             as_attachment=request.args.get("download") == "1", download_name=name)
        response.headers["Cache-Control"] = "no-store"
        return response

    @app.post("/api/files/<int:file_id>/versions")
    def save(file_id):
        data = body()
        ws = workspace()
        kind = ws.file(file_id)["kind"]
        if kind == "text":
            value = data.get("text")
            if not isinstance(value, str) or len(value.encode("utf-8")) > 512 * 1024 or "\x00" in value:
                raise Problem("Provide UTF-8 text up to 512 KiB, without NUL characters.")
        else:
            value = draft_pixels(data)
        return jsonify(ws.save(file_id, integer(data.get("branch_id"), "Branch ID"),
                               integer(data.get("base_version"), "Base version"), value, message(data))), 201

    @app.post("/api/files/<int:file_id>/branches")
    def branch(file_id):
        data = body()
        if not isinstance(data.get("name"), str):
            raise Problem("Provide a branch name.")
        return jsonify(workspace().create_branch(file_id, integer(data.get("version_id"), "Version ID"), data["name"])), 201

    @app.post("/api/files/<int:file_id>/restore")
    def restore(file_id):
        data = body()
        return jsonify(workspace().restore(file_id, integer(data.get("branch_id"), "Branch ID"),
                       integer(data.get("version_id"), "Version ID"), integer(data.get("expected_head"), "Expected head"),
                       message(data) if "message" in data else None)), 201

    @app.get("/api/versions/<int:version_id>/tree")
    def tree(version_id):
        against = request.args.get("against", type=int)
        depth = max(0, min(12, request.args.get("depth", 5, type=int)))
        return jsonify(workspace().tree(version_id, against, depth))

    @app.get("/api/nodes/<key>")
    def inspect(key):
        return jsonify(workspace().inspect(key))

    @app.get("/api/files/<int:file_id>/analytics")
    def analytics(file_id):
        ws = workspace()
        data = ws.analytics(file_id)
        data["workspace_database_bytes"] = sum(p.stat().st_size for p in (
            Path(app.config["DATABASE"]), Path(app.config["DATABASE"] + "-wal")) if p.exists())
        return jsonify(data)

    @app.get("/api/compare")
    def compare():
        a, b = request.args.get("a", type=int), request.args.get("b", type=int)
        if a is None or b is None:
            raise Problem("Choose two versions.")
        return jsonify(workspace().compare(a, b))

    @app.post("/api/compare-preview")
    def compare_preview():
        data = body()
        ws = workspace()
        version_id = integer(data.get("version_id"), "Original version")
        version = ws.version(version_id)
        if ws.file(version["file_id"])["kind"] != "image":
            raise Problem("Choose a photo.")
        return jsonify(ws.compare_images(ws.content(version_id), draft_pixels(data)))

    @app.post("/api/picture-structure")
    def picture_structure():
        data = body()
        return jsonify(workspace().picture_structure(
            integer(data.get("version_id"), "Current version"),
            integer(data.get("against"), "Original version"),
            draft_pixels(data) if "image" in data else None))

    return app


if __name__ == "__main__":
    create_app().run(host="127.0.0.1", port=int(os.environ.get("PORT", "5050")), debug=False)
