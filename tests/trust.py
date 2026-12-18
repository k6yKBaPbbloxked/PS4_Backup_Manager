from pathlib import Path
import hashlib
import ssl

bundle = Path("assets/ca-bundle.pem")
data = bundle.read_bytes()
assert hashlib.sha256(data).hexdigest() == "a41b5d356aea97a529fe27e0f7316d2f9d946d75927476cf9cf1b90637d00505"
assert data.count(b"-----BEGIN CERTIFICATE-----") == 121
assert data.count(b"-----END CERTIFICATE-----") == 121
context = ssl.create_default_context(cafile=str(bundle))
assert len(context.get_ca_certs()) >= 121
print("PASS: pinned CA bundle parses as 121 trust anchors")
