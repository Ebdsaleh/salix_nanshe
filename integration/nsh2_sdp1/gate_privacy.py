"""Sanitize tool diagnostics before displaying or retaining them."""

import os
import re
import xml.etree.ElementTree as ET

MASK = "[REDACTED]"
KEY = (
    r"(?:[a-z0-9_.-]*[_\-.])?(?:password|passwd|pwd|passphrase|authorization|cookie|"
    r"secret|token|credential|api[_-]?key|access[_-]?key|private[_-]?key|client[_-]?secret|"
    r"accesstoken|refreshtoken|signature|sig|connectionstring|pat|proxy[_-]?auth|auth[_-]?token)"
)
SENSITIVE = re.compile(KEY, re.IGNORECASE)
ASSIGNMENT = re.compile(
    rf"""(?im)(?<!\w)(?:(?:-|/)D[ \t]*|--?)?{KEY}(?::(?:STRING|INTERNAL|FILEPATH|PATH))?["']?[ \t]*(?:[:=]|[ \t]+)[ \t]*[^\r\n]*"""
)
CREDENTIAL = re.compile(
    r"(?i)\b(?:bearer|basic)\s+\S+|(?:https?|ssh)://[^\s<>]+"
    r"|\b(?:gh[pousr]_|github_pat_|sk-|xox[baprs]-|AKIA)[a-z0-9_.-]+"
    r"|\beyJ[a-z0-9_-]+\.[a-z0-9_-]+\.[a-z0-9_-]+"
)
PRIVATE = re.compile(
    r"-----BEGIN [A-Z0-9 ]*PRIVATE KEY-----.*?(?:-----END [A-Z0-9 ]*PRIVATE KEY-----|\Z)",
    re.DOTALL,
)
CONTROL = re.compile(r"\x1b\[[0-?]*[ -/]*[@-~]|[\x00-\x08\x0b\x0c\x0e-\x1f\x7f]")


def sanitize(value):
    """Retain full diagnostic streams, withholding credential values and control bytes."""
    value = CONTROL.sub("", value)
    value = PRIVATE.sub(MASK, value)
    for key, secret in os.environ.items():
        if key != "PWD" and len(secret) >= 4 and SENSITIVE.fullmatch(key):
            value = value.replace(secret, MASK)
    return ASSIGNMENT.sub(MASK, CREDENTIAL.sub(MASK, value))


def clean_report(raw):
    # Keep original bytes when safe. Decode XML entities before matching secrets.
    text = raw.decode("utf-8", "backslashreplace")
    if re.search(r"<!DOCTYPE|<!ENTITY", text, re.IGNORECASE) or "\x00" in text:
        return b"<rejected>Unsafe XML declaration or encoding</rejected>"
    try:
        root = ET.fromstring(text)
    except ET.ParseError:
        return sanitize(text).encode("utf-8")
    changed = sanitize(text) != text
    for node in root.iter():
        private = SENSITIVE.fullmatch(
            node.tag.rsplit("}", 1)[-1]
        ) or SENSITIVE.fullmatch(node.get("name", ""))
        for name, value in node.attrib.items():
            safe = (
                MASK
                if SENSITIVE.fullmatch(name) or (private and name == "value")
                else sanitize(value)
            )
            if safe != value:
                changed = True
                node.set(name, safe)
        body = MASK if private and node.text else sanitize(node.text or "")
        tail = sanitize(node.tail or "")
        if body != (node.text or "") or tail != (node.tail or ""):
            changed = True
            node.text, node.tail = body, tail
    return ET.tostring(root, encoding="utf-8") if changed else raw
