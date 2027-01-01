"""Isolated Linux process check. Use a fresh private build directory."""
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile


def main():
    src = Path(__file__).resolve().parent
    build = Path(sys.argv[1]).resolve()
    build.mkdir(mode=0o700, exist_ok=True)
    with tempfile.TemporaryDirectory() as d:
        key = Path(d) / 'ephemeral.pem'
        subprocess.run(['openssl', 'genpkey', '-algorithm', 'EC', '-pkeyopt',
                        'ec_paramgen_curve:prime256v1', '-out', key], check=True)
        pub = subprocess.check_output(['openssl', 'pkey', '-in', key, '-pubout', '-outform', 'DER'])
        if len(pub) != 91 or pub[-65] != 4:
            raise ValueError("unexpected public point")
        subprocess.run(['cmake', '-S', src, '-B', build, '-GNinja', '-DCMAKE_BUILD_TYPE=Release',
                        '-DNANSHE_AP1_PROVIDER_KEY=' + pub[-64:].hex()], check=True)
        subprocess.run(['cmake', '--build', build, '-j4', '--target', 'nanshe-packet',
                        'ap1_sender_fixture'], check=True)
        endpoint = build / 'core' / 'B05-test-only-receiver'
        config = json.loads(subprocess.check_output([endpoint, '--describe-ap1-scan']))
        if (not config['configured'] or config['provider'] != 'B05.FIXTURE' or
                config['production'] or config['pin_sha256'] != hashlib.sha256(pub[-64:]).hexdigest()):
            raise RuntimeError("wrong adapter or key")
        print("PASS disposable provider and key fingerprint readback", flush=True)
        sender = build / 'core' / 'B05-test-only-sender'
        subprocess.run([sys.executable, '-B', src.parent / 'ap1_demo.py', endpoint, sender, 'Signed'],
                       env=dict(os.environ, AP1_DISPOSABLE_TEST_KEY=str(key)), check=True, timeout=90)


if __name__ == '__main__':
    main()
