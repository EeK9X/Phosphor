"""Stand-in for GitHub's contents API in tests/update_test.sh.

GET /repos/EeK9X/Phosphor/contents/<file>?ref=builds  -> latest.json as is; a zip answers 302 to /cdn/<file>
                                                        (as GitHub redirects to its file host). A missing
                                                        file answers 404. The repository is public: no token needed.
GET /cdn/<file>                                      -> the file.
Every request is logged as "GET <path> auth=yes|no".
usage: python3 -I update_server.py <folder> <port>
"""
import http.server
import os
import sys

ROOT = sys.argv[1]
PORT = int(sys.argv[2])
PREFIX = "/repos/EeK9X/Phosphor/contents/"


class Handler(http.server.BaseHTTPRequestHandler):
    def log_message(self, *args):
        pass

    def send_file(self, name):
        path = os.path.join(ROOT, os.path.basename(name))
        if not os.path.isfile(path):
            self.send_response(404)
            self.end_headers()
            return
        with open(path, "rb") as f:
            data = f.read()
        self.send_response(200)
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)

    def do_GET(self):
        auth = "yes" if self.headers.get("Authorization", "").startswith("Bearer ") else "no"
        print(f"GET {self.path} auth={auth}", flush=True)
        if self.path.startswith(PREFIX):
            name = self.path[len(PREFIX):].split("?")[0]
            if name.endswith(".zip"):
                self.send_response(302)
                self.send_header("Location", f"http://127.0.0.1:{PORT}/cdn/{name}")
                self.end_headers()
                return
            self.send_file(name)
        elif self.path.startswith("/cdn/"):
            self.send_file(self.path[len("/cdn/"):])
        else:
            self.send_response(404)
            self.end_headers()


http.server.HTTPServer(("127.0.0.1", PORT), Handler).serve_forever()
