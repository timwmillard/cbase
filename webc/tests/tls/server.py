# HTTPS server for tls_test: run.sh passes the certificate and key. Prints
# its port; answers every GET with 200 "secure" (and closes the
# connection for /close).
import http.server, ssl, sys

class H(http.server.BaseHTTPRequestHandler):
    protocol_version = 'HTTP/1.1'
    def do_GET(self):
        if self.path in ('/until-close', '/until-close-clean'):
            # A body that ends when the connection does (no length). Only
            # -clean ends the TLS session properly, with close_notify.
            self.send_response(200)
            self.send_header('Connection', 'close')
            self.end_headers()
            self.wfile.write(b'secure until close')
            self.wfile.flush()
            self.close_connection = True
            if self.path == '/until-close-clean':
                self.connection.unwrap()
            else:
                self.connection.shutdown(2)  # TCP FIN, no close_notify
            return
        body = b'secure'
        self.send_response(200)
        self.send_header('Content-Length', str(len(body)))
        if self.path == '/close':  # a new connection for every request
            self.send_header('Connection', 'close')
            self.close_connection = True
        self.end_headers()
        self.wfile.write(body)
    def log_message(self, *a):
        pass

ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
ctx.load_cert_chain(sys.argv[1], sys.argv[2])
srv = http.server.ThreadingHTTPServer(('127.0.0.1', 0), H)
srv.socket = ctx.wrap_socket(srv.socket, server_side=True)
print(srv.server_address[1], flush=True)
srv.serve_forever()
