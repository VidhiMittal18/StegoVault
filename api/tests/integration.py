#!/usr/bin/env python3
"""HTTP integration checks for a running StegoVault API and PostgreSQL database."""

import json
import os
import struct
import urllib.error
import urllib.request
import uuid


BASE_URL = os.environ.get("STEGOVAULT_API_URL", "http://127.0.0.1:8080").rstrip("/")


def request(path, method="GET", body=None, headers=None, expected=200):
    request_headers = dict(headers or {})
    if isinstance(body, dict):
        body = json.dumps(body).encode()
        request_headers["Content-Type"] = "application/json"
    req = urllib.request.Request(
        BASE_URL + path, data=body, headers=request_headers, method=method
    )
    try:
        with urllib.request.urlopen(req, timeout=15) as response:
            status, response_headers, content = (
                response.status,
                response.headers,
                response.read(),
            )
    except urllib.error.HTTPError as error:
        status, response_headers, content = (
            error.code,
            error.headers,
            error.read(),
        )
    if status != expected:
        raise AssertionError(
            f"{method} {path}: expected HTTP {expected}, got {status}: "
            f"{content[:300]!r}"
        )
    return response_headers, content


def make_bmp(width, height):
    row_bytes = width * 3
    stride = (row_bytes + 3) & ~3
    pixels = bytearray()
    for y in range(height):
        for x in range(width):
            pixels.extend(((x * 7 + y) & 255, (y * 11 + x) & 255, (x + y * 3) & 255))
        pixels.extend(b"\0" * (stride - row_bytes))
    header = struct.pack(
        "<2sIHHI" "IiiHHIIiiII",
        b"BM",
        54 + len(pixels),
        0,
        0,
        54,
        40,
        width,
        height,
        1,
        24,
        0,
        len(pixels),
        2835,
        2835,
        0,
        0,
    )
    return header + pixels


def multipart(fields, files):
    boundary = "sv-" + uuid.uuid4().hex
    chunks = []
    for name, value in fields.items():
        chunks.extend(
            [
                f"--{boundary}\r\n".encode(),
                f'Content-Disposition: form-data; name="{name}"\r\n\r\n'.encode(),
                value.encode(),
                b"\r\n",
            ]
        )
    for name, filename, content_type, content in files:
        chunks.extend(
            [
                f"--{boundary}\r\n".encode(),
                (
                    f'Content-Disposition: form-data; name="{name}"; '
                    f'filename="{filename}"\r\n'
                ).encode(),
                f"Content-Type: {content_type}\r\n\r\n".encode(),
                content,
                b"\r\n",
            ]
        )
    chunks.append(f"--{boundary}--\r\n".encode())
    return b"".join(chunks), f"multipart/form-data; boundary={boundary}"


def refresh_cookie(headers):
    cookie = headers.get("Set-Cookie", "")
    token = cookie.split(";", 1)[0]
    if not token.startswith("refresh_token="):
        raise AssertionError(f"Refresh cookie not returned: {cookie!r}")
    return token


def main():
    email = "phase2-" + uuid.uuid4().hex + "@example.test"
    password = "integration-test-password-42"

    _, registration = request(
        "/api/v1/auth/register", "POST", {"email": email, "password": password}, expected=200
    )
    access = json.loads(registration)["access_token"]
    _, missing = request("/api/v1/me", expected=401)
    if json.loads(missing)["error"]["code"] != "unauthorized":
        raise AssertionError("Missing-token response did not use the documented error shape")
    _, profile = request("/api/v1/me", headers={"Authorization": "Bearer " + access})
    if json.loads(profile)["email"] != email:
        raise AssertionError("Profile did not match the registered account")

    _, duplicate = request(
        "/api/v1/auth/register",
        "POST",
        {"email": email, "password": password},
        expected=409,
    )
    del duplicate
    _, known_user_failure = request(
        "/api/v1/auth/login",
        "POST",
        {"email": email, "password": "incorrect-integration-password"},
        expected=401,
    )
    _, unknown_user_failure = request(
        "/api/v1/auth/login",
        "POST",
        {
            "email": "missing-" + uuid.uuid4().hex + "@example.test",
            "password": "incorrect-integration-password",
        },
        expected=401,
    )
    known_error = json.loads(known_user_failure)["error"]
    unknown_error = json.loads(unknown_user_failure)["error"]
    if (known_error["code"], known_error["message"]) != (
        unknown_error["code"],
        unknown_error["message"],
    ):
        raise AssertionError("Login responses reveal whether an email is registered")

    login_headers, login = request(
        "/api/v1/auth/login", "POST", {"email": email, "password": password}
    )
    access = json.loads(login)["access_token"]
    old_cookie = refresh_cookie(login_headers)
    signature_start = access.rfind(".") + 1
    bad_access = access[:signature_start] + (
        "A" if access[signature_start] != "A" else "B"
    ) + access[signature_start + 1 :]
    request("/api/v1/me", headers={"Authorization": "Bearer " + bad_access}, expected=401)

    rotated_headers, rotated = request(
        "/api/v1/auth/refresh", "POST", b"", {"Cookie": old_cookie}
    )
    new_access = json.loads(rotated)["access_token"]
    new_cookie = refresh_cookie(rotated_headers)
    request("/api/v1/auth/refresh", "POST", b"", {"Cookie": old_cookie}, expected=401)
    request("/api/v1/auth/refresh", "POST", b"", {"Cookie": new_cookie}, expected=401)

    login_headers, login = request(
        "/api/v1/auth/login", "POST", {"email": email, "password": password}
    )
    del login_headers
    access = json.loads(login)["access_token"]
    authorization = {"Authorization": "Bearer " + access}
    bmp = make_bmp(64, 64)
    secret = b"HTTP encode/decode integration round trip\n"
    cover_body, cover_type = multipart(
        {"password": "payload-password", "placement": "seq", "bits": "1"},
        [("cover", "cover.bmp", "image/bmp", bmp), ("file", "secret.txt", "text/plain", secret)],
    )
    _, encoded = request(
        "/api/v1/encode",
        "POST",
        cover_body,
        {**authorization, "Content-Type": cover_type},
    )
    decode_body, decode_type = multipart(
        {"password": "payload-password"},
        [("image", "stego.bmp", "image/bmp", encoded)],
    )
    _, recovered = request(
        "/api/v1/decode",
        "POST",
        decode_body,
        {**authorization, "Content-Type": decode_type},
    )
    if recovered != secret:
        raise AssertionError("HTTP encode/decode did not reproduce the uploaded secret")

    capacity_body, capacity_type = multipart(
        {}, [("image", "cover.bmp", "image/bmp", bmp)]
    )
    _, capacity = request(
        "/api/v1/capacity",
        "POST",
        capacity_body,
        {**authorization, "Content-Type": capacity_type},
    )
    if set(json.loads(capacity)["capacity_bytes"]) != {"1", "2", "4"}:
        raise AssertionError("Capacity endpoint omitted a bit depth")

    if not new_access:
        raise AssertionError("Refresh endpoint did not issue an access token")
    print("API integration checks passed.")


if __name__ == "__main__":
    main()
