#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""A stand-in for greetd that speaks its IPC protocol, for testing strata-greet.

Usage: greetd-mock.py SOCKET PASSWORD LOGFILE
Accepts any user whose password is PASSWORD; first sends an info message,
then a secret prompt, like PAM does. Every request is appended to LOGFILE
(passwords replaced with ***), and the process exits after start_session.
"""
import json, os, socket, struct, sys

path, password, log = sys.argv[1], sys.argv[2], sys.argv[3]
try:
    os.unlink(path)
except FileNotFoundError:
    pass
srv = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
srv.bind(path)
srv.listen(1)

def recv(c):
    head = c.recv(4, socket.MSG_WAITALL)
    if len(head) < 4:
        return None
    n = struct.unpack("=I", head)[0]
    return json.loads(c.recv(n, socket.MSG_WAITALL))

def send(c, obj):
    data = json.dumps(obj).encode()
    c.sendall(struct.pack("=I", len(data)) + data)

def note(obj):
    shown = dict(obj)
    if "response" in shown and shown["response"] is not None:
        shown["response"] = "***" if shown["response"] == password else "<wrong>"
    with open(log, "a") as f:
        f.write(json.dumps(shown, sort_keys=True) + "\n")

conn, _ = srv.accept()
step = None
while True:
    req = recv(conn)
    if req is None:
        break
    note(req)
    t = req.get("type")
    if t == "create_session":
        step = "info"
        send(conn, {"type": "auth_message", "auth_message_type": "info", "auth_message": "Welcome"})
    elif t == "post_auth_message_response":
        if step == "info":
            step = "secret"
            send(conn, {"type": "auth_message", "auth_message_type": "secret", "auth_message": "Password:"})
        elif step == "secret":
            step = None
            if req.get("response") == password:
                send(conn, {"type": "success"})
            else:
                send(conn, {"type": "error", "error_type": "auth_error", "description": "pam_authenticate: AUTH_ERR"})
    elif t == "cancel_session":
        send(conn, {"type": "success"})
    elif t == "start_session":
        send(conn, {"type": "success"})
        break
conn.close()
