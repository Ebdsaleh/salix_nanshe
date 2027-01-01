"""Generate private offline fixtures for the process and Win32 witnesses."""

import subprocess
import sys
import tempfile
from pathlib import Path

from tiny_model import write

if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="Startup tests ") as tmp:
        granite = Path(tmp) / "one granite.gguf"
        qwen = Path(tmp) / "two qwen.gguf"
        write(granite, "granite")
        write(qwen, "qwen2")
        subprocess.run([sys.argv[1], sys.argv[2], "startup", granite, qwen], check=True)
