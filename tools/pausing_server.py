import argparse
import socket
import threading
import time

RESPONSE = (
    b"HTTP/1.1 200 OK\r\n"
    b"Content-Type: text/plain\r\n"
    b"Content-Length: 13\r\n"
    b"\r\n"
    b"hello, world!"
)


class PausingServer:
    def __init__(self, pause_ms, every):
        self.pause_seconds = pause_ms / 1000.0
        self.every = every
        self.gate = threading.Condition()
        self.paused_until = 0.0
        self.served = 0
        self.lock = threading.Lock()

    def next_ticket(self):
        with self.lock:
            self.served += 1
            return self.served

    def maybe_pause(self, ticket):
        if self.every <= 0 or ticket % self.every != 0:
            return
        with self.gate:
            self.paused_until = time.monotonic() + self.pause_seconds
            self.gate.notify_all()

    def wait_for_gate(self):
        while True:
            with self.gate:
                remaining = self.paused_until - time.monotonic()
            if remaining <= 0:
                return
            time.sleep(min(remaining, 0.01))

    def handle(self, conn):
        conn.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        conn.settimeout(10.0)
        buffered = b""
        with conn:
            while True:
                try:
                    chunk = conn.recv(65536)
                except OSError:
                    return
                if not chunk:
                    return
                buffered += chunk

                while b"\r\n\r\n" in buffered:
                    _, buffered = buffered.split(b"\r\n\r\n", 1)
                    ticket = self.next_ticket()
                    self.maybe_pause(ticket)
                    self.wait_for_gate()
                    try:
                        conn.sendall(RESPONSE)
                    except OSError:
                        return


def main():
    parser = argparse.ArgumentParser(
        description="a fast http server that stalls every N responses, the way a gc pause does"
    )
    parser.add_argument("--port", type=int, default=8080)
    parser.add_argument("--host", default="127.0.0.1")
    parser.add_argument("--pause-ms", type=int, default=200)
    parser.add_argument("--every", type=int, default=2000)
    parser.add_argument("--duration", type=float, default=120.0)
    arguments = parser.parse_args()

    server = PausingServer(arguments.pause_ms, arguments.every)

    listener = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    listener.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    listener.bind((arguments.host, arguments.port))
    listener.listen(512)
    listener.settimeout(0.5)

    print("listening on %s:%d, pausing %dms every %d responses"
          % (arguments.host, listener.getsockname()[1], arguments.pause_ms, arguments.every),
          flush=True)

    deadline = time.monotonic() + arguments.duration
    while time.monotonic() < deadline:
        try:
            conn, _ = listener.accept()
        except socket.timeout:
            continue
        except OSError:
            break
        worker = threading.Thread(target=server.handle, args=(conn,))
        worker.daemon = True
        worker.start()

    listener.close()


if __name__ == "__main__":
    main()
