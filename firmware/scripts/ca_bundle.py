"""Build ESP's compact CA bundle from certifi (public roots, no credentials).

Format matches Arduino ESP32 2.0.17 arduino_esp_crt_bundle_set.
Only DER framing is parsed; trust decisions come from certifi's root store.
"""
from pathlib import Path
import re
import ssl
import struct
import certifi


def children(data, start=0):
    def tlv(offset):
        tag = data[offset]
        size = data[offset + 1]
        cursor = offset + 2
        if size & 128:
            count = size & 127
            if not 1 <= count <= 4:
                raise ValueError('Invalid DER length')
            size = int.from_bytes(data[cursor:cursor + count], 'big')
            cursor += count
        end = cursor + size
        if end > len(data):
            raise ValueError('Truncated DER')
        return tag, cursor, end
    _, cursor, end = tlv(start)
    result = []
    while cursor < end:
        tag, body, stop = tlv(cursor)
        result.append((tag, cursor, body, stop))
        cursor = stop
    if cursor != end:
        raise ValueError('Invalid DER structure')
    return result


def generate(project):
    roots = Path(certifi.where()).read_text()
    entries = []
    for pem in re.findall(r'-----BEGIN CERTIFICATE-----.*?-----END CERTIFICATE-----', roots, re.S):
        der = ssl.PEM_cert_to_DER_cert(pem)
        tbs = children(der)[0]
        fields = children(der, tbs[1])
        offset = 1 if fields[0][0] == 0xa0 else 0
        subject, key = fields[offset + 4], fields[offset + 5]
        name, public_key = der[subject[1]:subject[3]], der[key[1]:key[3]]
        entries.append((name, public_key))
    if not entries:
        raise ValueError('No trusted roots found')
    entries.sort(key=lambda pair: pair[0])
    bundle = struct.pack('>H', len(entries))
    for name, key in entries:
        bundle += struct.pack('>HH', len(name), len(key)) + name + key
    target = Path(project) / 'generated/ca_bundle.h'
    target.parent.mkdir(parents=True, exist_ok=True)
    contents = '#pragma once\n#include <stdint.h>\nstatic const uint8_t CA_BUNDLE[] = {\n'
    for i in range(0, len(bundle), 24):
        contents += ','.join(str(b) for b in bundle[i:i+24]) + ',\n'
    contents += '};\n'
    if not target.exists() or target.read_text() != contents:
        target.write_text(contents)
    print('TLS root bundle: %d public roots, %d bytes' % (len(entries), len(bundle)))


if 'Import' in globals():
    Import('env')
    generate(env.subst('$PROJECT_DIR'))
elif __name__ == '__main__':
    generate(Path(__file__).resolve().parents[1])
