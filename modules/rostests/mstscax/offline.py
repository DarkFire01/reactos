"""AMD64 offline test. All imports are simulated, including SSPI and Winsock."""
from pathlib import Path
import hashlib
import re
import struct
import uuid
import pefile
import unicorn as u
from unicorn.x86_const import (
    UC_X86_REG_RAX,
    UC_X86_REG_RCX,
    UC_X86_REG_RDX,
    UC_X86_REG_R8,
    UC_X86_REG_R9,
    UC_X86_REG_RSP,
    UC_X86_REG_RIP,
)
build = Path(__file__).resolve().parents[3] / 'output-VS-amd64'


hash_calls = {'BCryptOpenAlgorithmProvider', 'BCryptCreateHash', 'BCryptHashData',
              'BCryptFinishHash', 'BCryptDestroyHash', 'BCryptCloseAlgorithmProvider'}


def simulate_hash(m, name, objects, a, b, c):
    if name == 'BCryptOpenAlgorithmProvider':
        algorithm = bytes(m.mem_read(b, 16)).decode('utf-16le', errors='ignore').split('\0')[0]
        objects[1] = algorithm
        m.mem_write(a, struct.pack('<Q', 1))
    elif name == 'BCryptCreateHash':
        objects[2] = hashlib.new(objects[a])
        m.mem_write(b, struct.pack('<Q', 2))
    elif name == 'BCryptHashData':
        objects[a].update(m.mem_read(b, c))
    elif name == 'BCryptFinishHash':
        digest = objects[a].digest()
        assert len(digest) == c
        m.mem_write(b, digest)
    elif name in ('BCryptDestroyHash', 'BCryptCloseAlgorithmProvider'):
        del objects[a]


def media_provider(cpu, imports):
    """Model delayed output and a stream change using the SDK vtable slots."""
    cpu.mem_map(0x300000, 0x2000000)
    here = 0x300000
    buffers = {}
    samples = {}
    times = {}
    queue = []
    changed = False
    software = False

    def allocate(size):
        nonlocal here
        pointer = here
        here += (size + 15) & ~15
        return pointer

    def put(address, value):
        cpu.mem_write(address, struct.pack('<Q', value))

    def create(kind, output):
        obj = allocate(8)
        table = allocate(48 * 8)
        put(obj, table)
        put(output, obj)
        for slot in range(48):
            address = 0x200100 + len(imports) * 16
            imports[address] = (kind, slot)
            cpu.mem_write(address, b'\xc3')
            put(table + 8 * slot, address)
        return obj

    def provider(name, a, b, c, d):
        nonlocal changed, software
        if name in ('CoInitializeEx', 'CoUninitialize', 'MFStartup', 'MFShutdown',
                    'OutputDebugStringW', 'printf', 'HeapFree'):
            return 0
        if name == 'GetProcessHeap':
            return 1
        if name == 'HeapAlloc':
            return allocate(c)
        if name == 'CoCreateInstance':
            output = cpu.mem_read(cpu.reg_read(UC_X86_REG_RSP) + 40, 8)
            create('transform', int.from_bytes(output, 'little'))
        elif name == 'MFCreateMediaType':
            create('type', a)
        elif name == 'MFCreateSample':
            create('sample', a)
        elif name == 'MFCreateAlignedMemoryBuffer':
            buffers[create('buffer', c)] = (allocate(a), a)
        elif name == ('transform', 8):
            create('type', b)
        elif name == ('type', 21):
            key = uuid.UUID(bytes_le=bytes(cpu.mem_read(b, 16)))
            if key == uuid.UUID('f7db8a2f-4f48-4ee8-ae31-8b6ebe558ae2'):
                software = c == 0
        elif name == ('transform', 15):
            assert software, 'Software decoding must be requested before setting the input type'
        elif name == ('transform', 14):
            assert c == 0
            create('type', d)
        elif name == ('type', 10):
            cpu.mem_write(c, uuid.UUID('3231564e-0000-0010-8000-00aa00389b71').bytes_le)
        elif name == ('type', 8):
            put(c, (16 << 32) | 16)
        elif name == ('type', 7):
            cpu.mem_write(c, struct.pack('<I', 16))
        elif name == ('buffer', 3):
            pointer, length = buffers[a]
            put(b, pointer)
            if d:
                cpu.mem_write(d, struct.pack('<I', length))
        elif name == ('sample', 42):
            samples[a] = b
        elif name == ('sample', 41):
            put(b, samples[a])
        elif name == ('sample', 36):
            times[a] = b
        elif name == ('sample', 35):
            put(b, times[a])
        elif name == ('transform', 24):
            pointer, length = buffers[samples[c]]
            assert length == 412 and cpu.mem_read(pointer, 5) == b'\0\0\0\1\x67'
            queue.append(times[c])
        elif name == ('transform', 7):
            cpu.mem_write(c, struct.pack('<III', 0, 384, 0))
        elif name == ('transform', 25):
            if len(queue) < 2:
                return 0xc00d6d72
            if not changed:
                changed = True
                return 0xc00d6d61
            sample = int.from_bytes(cpu.mem_read(d + 8, 8), 'little')
            times[sample] = queue.pop(0)
            pointer, length = buffers[samples[sample]]
            assert length == 384
            cpu.mem_write(pointer, bytes([96]) * 256 + bytes([128]) * 128)
        elif name not in (('transform', 16), ('transform', 23),
                          ('type', 22), ('type', 24), ('buffer', 4),
                          ('buffer', 6), ('sample', 21), ('sample', 38)):
            assert isinstance(name, tuple) and name[1] == 2, name
        return 0

    return provider


def profile_storage(cpu):
    """Keep the file round trip inside emulated memory."""
    files = {}
    handles = {}

    def read(address):
        end = address
        while cpu.mem_read(end, 2) != b'\0\0':
            end += 2
        return bytes(cpu.mem_read(address, end - address)).decode('utf-16le')

    def write(address, text):
        cpu.mem_write(address, (text + '\0').encode('utf-16le'))
        return len(text)

    def provider(name, a, b, c, d):
        if name == 'GetTempPathW':
            return write(b, 'C:\\tmp\\')
        if name == 'GetTempFileNameW':
            path = read(a) + read(b) + '.tmp'
            files[path] = b''
            write(d, path)
        elif name == 'GetFullPathNameW':
            path = read(a)
            cpu.mem_write(d, struct.pack('<Q', c + 2 * (path.rfind('\\') + 1)))
            return write(c, path)
        elif name == 'CreateFileW':
            path = read(a)
            assert path in files
            handles[11] = path
            return 11
        elif name == 'CloseHandle':
            del handles[a]
        elif name == 'WriteFile':
            raw = bytes(cpu.mem_read(b, c))
            assert raw[:2] == b'\xff\xfe'
            assert 'server port:i:3399\r\n' in raw.decode('utf-16le')
            files[handles[a]] = raw
            cpu.mem_write(d, struct.pack('<I', c))
        elif name == 'MoveFileExW':
            assert c & 1
            files[read(b)] = files.pop(read(a))
        elif name == 'GetFileSizeEx':
            cpu.mem_write(b, struct.pack('<Q', len(files[handles[a]])))
        elif name == 'ReadFile':
            raw = files[handles[a]]
            assert c == len(raw)
            cpu.mem_write(b, raw)
            cpu.mem_write(d, struct.pack('<I', c))
        elif name == 'DeleteFileW':
            del files[read(a)]
            assert not files and not handles
        elif name == 'wcslen':
            return len(read(a))
        elif name == '_vsnwprintf':
            fmt = read(c)
            values = []
            for i, spec in enumerate(re.findall('%(lu|s|u)', fmt)):
                v = int.from_bytes(cpu.mem_read(d + 8 * i, 8), 'little')
                values.append(read(v) if spec == 's' else v & 0xffffffff)
            text = fmt.replace('%lu', '%d') % tuple(values)
            assert len(text) < b
            return write(a, text)
        elif name == 'HeapAlloc':
            assert c < 0x10000
            return 0x170000
        else:
            assert name in ('HeapFree', 'GetProcessHeap'), name
        return 1
    return provider


def check_packets(target, symbol):
    image = pefile.PE(str(build / 'modules/rostests/mstscax' / target))
    base = image.OPTIONAL_HEADER.ImageBase
    cpu = u.Uc(u.UC_ARCH_X86, u.UC_MODE_64)
    cpu.mem_map(base, image.OPTIONAL_HEADER.SizeOfImage)
    cpu.mem_write(base, image.get_memory_mapped_image())
    cpu.mem_map(0x100000, 0x110000)
    cpu.mem_write(0x1ffff8, struct.pack('<Q', 0x200000))
    cpu.reg_write(UC_X86_REG_RSP, 0x1ffff8)
    symbols = image.DIRECTORY_ENTRY_EXPORT.symbols
    entry = next(item.address for item in symbols if item.name == symbol)
    imports = {}
    objects = {}
    for library in image.DIRECTORY_ENTRY_IMPORT:
        for item in library.imports:
            address = 0x200100 + len(imports) * 16
            imports[address] = item.name.decode() if item.name else str(item.ordinal)
            cpu.mem_write(address, b'\xc3')
            cpu.mem_write(item.address, struct.pack('<Q', address))

    media = media_provider(cpu, imports) if symbol != b'MediaTests' else None

    if symbol == b'FileTests':
        media = profile_storage(cpu)

    def simulate(m, address, size, context):
        name = imports[address]
        a, b, c = (m.reg_read(r) for r in (UC_X86_REG_RCX, UC_X86_REG_RDX, UC_X86_REG_R8))
        result = 0
        if name == '__chkstk':
            return
        if name in hash_calls:
            simulate_hash(m, name, objects, a, b, c)
        elif name == 'memcmp':
            result = int(m.mem_read(a, c) != m.mem_read(b, c))
        elif name in ('memcpy', 'memmove', 'memset'):
            data = bytes([b & 255]) * c if name == 'memset' else bytes(m.mem_read(b, c))
            m.mem_write(a, data)
            result = a
        elif media:
            result = media(name, a, b, c, m.reg_read(UC_X86_REG_R9))
        else:
            raise AssertionError(name)
        m.reg_write(UC_X86_REG_RAX, result)

    cpu.hook_add(u.UC_HOOK_CODE, simulate, begin=0x200100, end=0x20ffff)
    cpu.emu_start(base + entry, 0x200000, count=30000000 if symbol == b'ProtocolTests' else 12000000)
    assert cpu.reg_read(UC_X86_REG_RIP) == 0x200000
    line = cpu.reg_read(UC_X86_REG_RAX)
    assert line == 0, f'{target} line {line}'


def wavelet_frames(batch=False):
    def block(kind, data):
        return struct.pack('<HI', kind, len(data) + 6) + data

    def region(tile, levels=b''):
        header = struct.pack('<BHBBBHI', 64, 1, 1, len(levels) // 16, 1, 1, len(tile))
        rect = struct.pack('<HHHH', 0, 0, 64, 64)
        return block(0xccc4, header + rect + bytes([0x66]) * 5 + levels + tile)

    def write(data, context_id=77):
        return struct.pack('<HHIHHIBI', 2, 0, len(data) + 21, 0, 9, context_id, 0x20, len(data)) + data

    sync = block(0xccc0, struct.pack('<IH', 0xcaccacca, 0x100))
    context = block(0xccc3, struct.pack('<BHB', 0, 64, 1))
    begin = block(0xccc1, struct.pack('<IH', 1, 1))
    end = block(0xccc2, b'')
    gray = bytes.fromhex('00 00 08 08')
    if batch:
        tiles = bytearray()
        for index in range(32):
            fields = struct.pack('<BBBHHB4H', 0, 1, 2, index % 16, index // 16, 0, 4, 4, 4, 0)
            tiles += block(0xccc5, fields + gray * 3)
        header = struct.pack('<BHBBBHI', 64, 1, 3, 0, 1, 32, len(tiles))
        rect = struct.pack('<HHHH', 0, 0, 1024, 128)
        tables = bytes([0x66] * 5 + [0x77] * 5 + [0x88] * 5)
        yield write(sync + context + begin + block(0xccc4, header + rect + tables + tiles) + end)
    first = block(0xccc6, bytes(9) + struct.pack('<HHHH', 4, 4, 4, 0) + gray * 3)
    levels = bytes([50]) + bytes([0x11]) * 5 + bytes(10)
    yield write(sync + context + begin + region(first, levels) + end)
    refine = bytes(7) + bytes([255]) + struct.pack('<6H', 4, 11, 0, 0, 0, 0) + bytes.fromhex('00 00 1e cc')
    upgrade = block(0xccc7, refine + bytes([255]) * 10 + bytes([128]))
    yield write(begin + region(upgrade) + end)
    yield struct.pack('<HHIHI', 3, 0, 14, 0, 77)
    delta = bytes.fromhex('00 00 1e cd fd 94 00')
    fields = bytes(7) + bytes([1, 255]) + struct.pack('<4H', len(delta), 4, 4, 0)
    difference = block(0xccc6, fields + delta + gray * 2)
    yield write(sync + context + begin + region(difference) + end, context_id=4)
    yield struct.pack('<HHIHI', 3, 0, 14, 0, 4)


def run(protocol, reject, exchange=None, dialog=None, proof=None, fault=None, rfx=None):
    der = b'simulated self signed certificate'
    refused_cert = ('cancel', 'no', 'close')
    interactive = bool(proof and proof != 'strict')
    extra_round = proof in ('local', 'swapped', 'mutual')
    cert_key = r'Software\ReactOS\Terminal Server Client\Certificates'
    objects = {}
    p = pefile.PE(str(build / 'dll/win32/mstscax/mstscax.dll'))
    m = u.Uc(u.UC_ARCH_X86, u.UC_MODE_64)
    base = p.OPTIONAL_HEADER.ImageBase
    m.mem_map(base, p.OPTIONAL_HEADER.SizeOfImage)
    m.mem_write(base, p.get_memory_mapped_image())
    m.mem_map(0x100000, 0x2000000)

    def read_pointer(a):
        return int.from_bytes(m.mem_read(a, 8), 'little')

    def put(a, v):
        m.mem_write(a, v.to_bytes(8, 'little'))

    def alloc(n):
        nonlocal here
        v = here
        here += (n + 15) & ~15
        return v
    here = 0x300000

    def guid(s):
        a = alloc(16)
        m.mem_write(a, uuid.UUID(s).bytes_le)
        return a
    regs = [UC_X86_REG_RCX, UC_X86_REG_RDX, UC_X86_REG_R8, UC_X86_REG_R9]
    names = {}
    for d in p.DIRECTORY_ENTRY_IMPORT:
        for x in d.imports:
            addr = 0x210000 + 16 * len(names)
            names[addr] = x.name.decode()
            m.mem_write(addr, b'\xc3')
            put(x.address, addr)
    events = []
    prompt = []
    modal = []
    fields = {}
    if dialog:
        ui = pefile.PE(str(build / 'dll/win32/credui/credui.dll'))
        start = ui.OPTIONAL_HEADER.ImageBase
        m.mem_map(start, ui.OPTIONAL_HEADER.SizeOfImage)
        m.mem_write(start, ui.get_memory_mapped_image())
        for dep in ui.DIRECTORY_ENTRY_IMPORT:
            for item in dep.imports:
                addr = 0x210000 + 16 * len(names)
                names[addr] = item.name.decode() if item.name else str(item.ordinal)
                if dep.dll.lower() == b'comctl32.dll' and item.ordinal == 410:
                    names[addr] = 'SetWindowSubclass'
                m.mem_write(addr, b'\xc3')
                put(item.address, addr)
        entry = next(x.address for x in ui.DIRECTORY_ENTRY_EXPORT.symbols
                     if x.name == b'CredUIPromptForCredentialsW')
        stub = next(k for k, v in names.items() if v == 'CredUIPromptForCredentialsW')
        m.mem_write(stub, b'\x48\xb8' + struct.pack('<Q', start + entry) + b'\xff\xe0')

    def wide(addr):
        end = addr
        while m.mem_read(end, 2) != bytes(2):
            end += 2
        return m.mem_read(addr, end - addr).decode('utf-16le')

    def write_text(addr, value):
        m.mem_write(addr, (value + '\0').encode('utf-16le'))
        return len(value)

    tests = Path(__file__).with_name('protocol.cpp').read_text()

    def vector(name):
        return bytes((int(v, 16) for v in re.findall('0x[0-9a-f]+', re.search('BYTE ' + name + '\\[\\] =\\s*\\{(.+?)\\};', tests, re.S)[1])))
    received = bytearray(vector('Confirm'))
    received[15] = protocol
    received += b'abc'
    if extra_round:
        received += b'def'
    if protocol == 8:
        received += bytes(4)
    received += vector('DynamicResponse')
    received += vector('Attach')[:-1] + b'\x04'

    def join(n):
        return vector('GlobalJoin')[:10] + b'\x04' + n.to_bytes(2, 'big') * 2
    received += join(1005) + join(1003) + join(1004)
    if not exchange:
        received += vector('ValidClient')
    else:
        def license_pdu(kind, body):
            packet = bytearray(vector('ValidClient')[:18])
            packet += struct.pack('<BBH', kind, 3, 4 + len(body)) + body
            packet[3] = len(packet)
            packet[13] = len(packet) - 14
            return packet

        def sized(data):
            return struct.pack('<I', len(data)) + data

        def sealed(plain):
            salt = bytes.fromhex('f0f802b3405df47717f9b208b684524d')
            inner = hashlib.sha1(salt + b'\x36' * 40 + sized(plain)).digest()
            mac = hashlib.md5(salt + b'\x5c' * 48 + inner).digest()
            return struct.pack('<HH', 9, len(plain)) + plain + mac

        product = sized(b'X\0\0\0') + sized(b'Y\0\0\0')
        request = bytes(range(32, 64)) + bytes(4) + product
        request += struct.pack('<HHIHHIHH', 13, 4, 1, 3, 0, 1, 14, 2) + b'S\0'
        received += license_pdu(1, request)
        if exchange == 'reset':
            received += license_pdu(255, struct.pack('<III', 6, 3, 4))
            received += license_pdu(1, request)
        else:
            received += license_pdu(255, struct.pack('<III', 6, 4, 4))
        received += license_pdu(2, bytes(4) + sealed(b'test'))
        if exchange == 'bad':
            received[-1] ^= 1
        scope = b'X\0' if exchange == 'scope' else b'S\0'
        grant = bytes(4) + sized(scope) + product + sized(b'fixture')
        received += license_pdu(4 if exchange == 'cached' else 3, sealed(grant))
        if exchange == 'altered':
            received[-1] ^= 1
    demand = bytearray(vector('Demand'))
    idx = demand.find(bytes([0, 5, 208, 2]))
    assert idx > 0
    demand[idx:idx + 4] = bytes([2, 0, 2, 0])
    enhanced = protocol == 8
    if enhanced:
        capabilities = struct.pack('<HHH', 13, 88, 0x135) + bytes(82)
        capabilities += struct.pack('<HHI', 26, 8, 1048576)
        capabilities += struct.pack('<HHII', 28, 12, 0x52, 0)
        demand[-4:-4] = capabilities
        demand[14] += len(capabilities)
        demand[26] += len(capabilities)
        demand[32] += 3
        demand[13:14] = struct.pack('>H', 0x8000 | demand[14])
        demand[3] = len(demand)

    def channel(data):
        packet = bytearray(vector('OpenGraphics')[:22]) + data
        struct.pack_into('<I', packet, 14, len(data))
        size = len(packet) - 14
        if size >= 128:
            packet[13:14] = struct.pack('>H', 0x8000 | size)
        else:
            packet[13] = size
        struct.pack_into('>H', packet, 2, len(packet))
        return packet

    if fault == 'server':
        notice = bytearray(vector('SyncReply'))
        notice[18:24] = bytes(6)
        notice[28] = 47
        notice[32:] = struct.pack('<I', 0x10c9)
        received += notice
    elif fault == 'packet':
        demand[16] = 0
    received += demand
    if fault == 'capabilities':
        notice = bytearray(vector('SyncReply'))
        notice[18:24] = bytes(6)
        notice[28] = 47
        notice[32:] = struct.pack('<I', 0x10ea)
        received += notice
    for nm in [
        'SyncReply',
        'CooperateReply',
        'Grant',
        'MapReply',
        'DynamicCaps',
        'OpenGraphics',
        'Version',
        'Surface',
        'MapSurface',
        'Start',
        'Solid',
        'First',
        'Last',
        'Move',
        'End',
    ]:
        if nm == 'DynamicCaps' and fault in ('desktop', 'logout', 'channel'):
            if fault == 'desktop':
                received += bytes([0, 5, 15, 0, 0])
            elif fault == 'channel':
                received += channel(b'\x00')
            else:
                notice = bytearray(vector('SyncReply'))
                notice[18:24] = bytes(6)
                notice[28] = 47
                notice[32:] = struct.pack('<I', 12)
                received += notice
            received += vector('SyncReply')
            break
        if enhanced and nm == 'DynamicCaps':
            payload = vector(nm)[22:]
            for flags, piece in [(1, payload[:3]), (0, payload[3:8]), (2, payload[8:])]:
                chunk = channel(piece)
                struct.pack_into('<II', chunk, 14, len(payload), flags)
                received += chunk
            bitmap = vector('Bitmap')[32:]
            received += bytes([0, 15, 0x21, 10, 0]) + bitmap[:10]
            received += bytes([0, 0x80, 26, 0x11, 20, 0]) + bitmap[10:]
            continue
        if enhanced and nm == 'OpenGraphics':
            received += channel(b'\x10\x02Microsoft::Windows::RDS::Input\0')
            received += channel(b'\x30\x02' + struct.pack('<HII', 1, 10, 0x30000))
            received += channel(b'\x30\x02' + struct.pack('<HI', 4, 6))
            received += channel(b'\x30\x02' + struct.pack('<HI', 5, 6))
        if nm == 'Solid' and (enhanced or fault == 'bitmap'):
            runs = b''.join(struct.pack('<I', 0x01000000 + i) for i in range(1, 5))
            bitmap = struct.pack('<BBIII', 4, 0, len(runs), 0, 0) + runs
            write = struct.pack('<HHIHHBHHHHI', 1, 0, 25 + len(bitmap), 1, 8, 0x21,
                                0, 0, 2, 2, len(bitmap))
            packet = channel(bytes.fromhex('30 01 e0 04') + write + bitmap)
            assert len(packet) == 81
            if fault == 'bitmap':
                packet[-1] = 5
            received += packet
            continue
        if fault == 'cache' and nm == 'Move':
            received += channel(bytes.fromhex('30 01 e0 04') + struct.pack('<HHIH', 8, 0, 10, 7))
            continue
        if enhanced and nm == 'Move':
            # A 128 by 64 ClearCodec tile with compressed luma and two raw chroma planes.
            luma = struct.pack('<BBBI', 80, 80, 255, 7059) + bytes(range(128)) * 8 + bytes(range(109))
            ns = struct.pack('<IIIIBBH', len(luma), 2048, 2048, 0, 3, 1, 0) + luma + bytes(4096)
            tile = struct.pack('<HHHHIB', 0, 0, 128, 64, len(ns), 1) + ns
            bitmap = struct.pack('<BBIII', 0, 1, 0, 0, len(tile)) + tile
            assert len(bitmap) == 5283
            write = struct.pack('<HHIHHBHHHHI', 1, 0, 25 + len(bitmap), 0, 8, 0x20,
                                1472, 64, 1600, 128, len(bitmap))
            received += channel(bytes.fromhex('30 01 e0 04') + write + bitmap)
            for index, frame in enumerate(wavelet_frames(bool(rfx))):
                packet = channel(bytes.fromhex('30 01 e0 04') + frame)
                if rfx and index == 0:
                    assert len(packet) == 1217
                received += packet
            if rfx:
                write = struct.pack('<HHIHHBHHHHI', 1, 0, 25 + len(rfx), 0, 3, 0x20,
                                    64, 0, 128, 64, len(rfx))
                received += channel(bytes.fromhex('30 01 e0 04') + write + rfx)
            commands = bytearray.fromhex('30 01 e0 04')
            for slot in range(1, 8):
                commands += struct.pack('<HHIHQHHHHH', 6, 0, 28, 1, slot, slot, 0, 0, 2, 1)
                if slot < 7:
                    commands += struct.pack('<HHIHHHHH', 7, 0, 18, slot, 1, 1, 0, 1)
                commands += struct.pack('<HHIH', 8, 0, 10, slot)
            packet = channel(commands)
            assert len(packet) == 401
            received += packet
        if enhanced and nm == 'Version':
            received += channel(bytes.fromhex('30 01 e0 24 09 e3 18 0a 63 18 dd 8e 58 dd 8c 63 18 c6 00 06'))
        elif enhanced and nm == 'Surface':
            surfaces = bytearray(vector(nm)[22:])
            surfaces[18] = 0x21
            for surface_id in (0, 2):
                surfaces += struct.pack('<HHIHHHB', 9, 0, 15, surface_id, 1600, 128, 0x20)
            surfaces += struct.pack('<HHIH', 10, 0, 10, 2)
            packet = channel(surfaces)
            assert len(packet) == 81
            received += packet
        else:
            received += vector(nm)
    sent = bytearray()
    calls = {}
    thread = []
    window = {}

    def fake(name, a, b, c, d):
        calls[name] = calls.get(name, 0) + 1
        sp = m.reg_read(UC_X86_REG_RSP)

        def arg(n):
            return read_pointer(sp + n * 8)

        def four(addr, v):
            m.mem_write(addr, struct.pack('<I', v))
        if name in [
            'InitializeCriticalSection',
            'DeleteCriticalSection',
            'EnterCriticalSection',
            'LeaveCriticalSection',
            'WSAStartup',
            'WSACleanup',
            'closesocket',
            'ioctlsocket',
            'connect',
            'getsockopt',
            'FreeAddrInfoW',
            'OutputDebugStringW',
            'DeleteSecurityContext',
            'FreeCredentialsHandle',
            'CertFreeCertificateChain',
            'CertFreeCertificateContext',
            'HeapFree',
            'CloseHandle',
            'DestroyWindow',
            'KillTimer',
        ]:
            return 0
        if name in hash_calls:
            simulate_hash(m, name, objects, a, b, c)
            return 0
        if name == 'CryptImportPublicKeyInfoEx2':
            put(arg(5), 3)
            return 1
        if name == 'BCryptGenRandom':
            m.mem_write(b, bytes(range(c)))
            return 0
        if name == 'BCryptGetProperty':
            four(c, 2048)
            four(arg(5), 4)
            return 0
        if name == 'BCryptEncrypt':
            assert c == 256
            m.mem_write(arg(7), bytes(c))
            four(arg(9), c)
            return 0
        if name == 'BCryptDestroyKey':
            return 0
        if name in ('GetComputerNameA', 'GetUserNameA'):
            m.mem_write(a, b'guest\0')
            four(b, 5 if name == 'GetComputerNameA' else 6)
            return 1
        if name == 'lstrlenA':
            return 5
        if name == 'RegOpenKeyExW':
            if proof and wide(b) == cert_key:
                assert a & 0xffffffff == 0x80000001 and proof != 'public'
                if proof in ('saved', 'changed', 'malformed'):
                    put(arg(5), 77)
                    return 0
                return 2
            if exchange == 'cached' and a & 0xffffffff == 0x80000001:
                put(arg(5), 5)
                return 0
            return 2
        if name == 'RegQueryValueExW':
            if a == 77:
                assert wide(b) == '[sample]:3399'
                four(d, 3)
                four(arg(6), 31 if proof == 'malformed' else 32)
                m.mem_write(arg(5), hashlib.sha256(der if proof != 'changed' else b'old').digest())
                return 0
            four(d, 3)
            four(arg(6), 7)
            if arg(5):
                m.mem_write(arg(5), b'fixture')
            return 0
        if name in ('CryptProtectData', 'CryptUnprotectData'):
            assert bytes(m.mem_read(read_pointer(a + 8), 7)) == b'fixture'
            storage = alloc(7)
            m.mem_write(storage, b'fixture')
            four(arg(7), 7)
            put(arg(7) + 8, storage)
            return 1
        if name == 'RegCreateKeyExW':
            if proof:
                assert wide(b) == cert_key and a & 0xffffffff == 0x80000001
                put(arg(8), 77)
                return 0
            put(arg(8), 5)
            return 0
        if name == 'RegSetValueExW' and a == 77:
            assert proof in ('remember', 'changed') and wide(b) == '[sample]:3399'
            assert d == 3 and arg(6) & 0xffffffff == 32
            assert m.mem_read(arg(5), 32) == hashlib.sha256(der).digest()
            return 0
        if name in ('RegSetValueExW', 'RegCloseKey', 'LocalFree'):
            return 0
        # Identity cipher isolates message layout and integrity from the provider.
        if name in ('CryptAcquireContextW', 'CryptImportKey', 'CryptDestroyKey',
                    'CryptReleaseContext', 'CryptEncrypt'):
            return 1
        if name == 'CoInitializeEx':
            return 0x80010106
        if name == 'SetWindowLongPtrW':
            window[b & 0xffffffff] = c
            return 1
        if name == 'GetWindowLongPtrW':
            return window[b & 0xffffffff]
        if name == 'VariantInit':
            m.mem_write(a, bytes(24))
            return 0
        if name == 'CreateErrorInfo':
            obj = alloc(72)
            put(a, obj)
            put(obj, obj + 8)
            for slot, label in ((0, 'SinkQuery'), (2, 'SinkRef'), (5, 'SetDescription')):
                stub_addr = 0x210000 + 16 * len(names)
                names[stub_addr] = label
                m.mem_write(stub_addr, b'\xc3')
                put(obj + 8 * (slot + 1), stub_addr)
            return 0
        if name == 'SetDescription':
            fields['detail'] = wide(b)
            return 0
        if name == 'SetErrorInfo':
            fields['published'] = bool(b)
            return 0
        if name == 'SinkQuery':
            put(c, a)
            return 0
        if name == 'SinkRef':
            return 1
        if name == 'SinkInvoke':
            if fault and b == 10:
                assert fields['published']
            variant = read_pointer(arg(6))
            events.append((b, read_pointer(variant + 8) & 0xffffffff if variant else None))
            return 0
        if name == 'CredUIPromptForCredentialsW':
            assert wide(b) == wide(read_pointer(a + 16)) == 'sample'
            assert arg(10) & 0xffffffff == 0x40082 and not read_pointer(arg(9)) & 0xffffffff
            assert wide(arg(5)) == 'tester' and not wide(arg(7))
            assert 'WSAStartup' not in calls
            prompt.extend([arg(5), arg(7)])
            if not dialog:
                write_text(arg(5), r'sample\tester')
                write_text(arg(7), 'fixture')
            return 0
        if name == 'LocalAlloc':
            return alloc(b)
        if name in ('LocalFree', 'GetEnvironmentVariableA', 'SetLastError'):
            return 0
        if name == 'DialogBoxParamW':
            assert b == (101 if proof else 100)
            if proof == 'missing':
                return -1
            if dialog == 'error':
                return -1
            modal.extend([d, arg(5)])
            m.emu_stop()
            return 0
        if name == 'GetLastError':
            if reject == 'chain':
                return 87
            if reject == 'policy':
                return 0
            return 1814
        if name == 'GetDlgItem':
            return b
        if name == 'CertGetNameStringW':
            fields['peer'] = a
            return write_text(arg(5), 'sample.test') + 1
        if name == 'CryptUIDlgViewCertificateW':
            assert read_pointer(a + 8) == 55 and read_pointer(a + 32) == fields['peer']
            assert read_pointer(a + 16) & 0x14 == 0x14
            return 1
        if name == 'EnableWindow':
            assert a == 105 and not b and proof == 'public'
            return 1
        if name == 'IsDlgButtonChecked' and proof:
            assert b == 105 and proof != 'public'
            return int(proof in ('remember', 'changed', 'mutual', 'swapped'))
        if name == 'SetWindowTextW':
            fields[a] = wide(b)
            return 1
        if name == 'SetDlgItemTextW':
            fields[b] = wide(c)
            return 1
        if name == 'SetFocus':
            fields['focus'] = a
            return 0
        if name == 'GetFocus':
            return fields['focus']
        if name == 'ShowWindow':
            assert a == 104 and b == 0
            return 1
        if name in ('CredEnumerateW', 'GetKeyState', 'SetWindowSubclass', 'IsDlgButtonChecked'):
            return 0
        if name == 'GetWindowTextLengthW':
            return len(fields[a])
        if name == 'GetWindowTextW':
            return write_text(b, fields[a])
        if name == 'GetDlgItemTextW':
            return write_text(c, fields[b])
        if name == 'EndDialog':
            fields['result'] = b
            return 1
        if name == 'wcschr':
            i = wide(a).find(chr(b & 0xffff))
            return a + 2 * i if i >= 0 else 0
        if name == 'GetAncestor':
            assert b == 2
            return 0
        if name in [
            'CreateEventW',
            'CreateWindowExW',
            'SetTimer',
            'socket',
            'GetProcessHeap',
            'select',
            'GetTickCount',
        ]:
            return 1
        if name == '_vsnwprintf':
            if 'RemoteFX Progressive' in wide(c):
                fields['wavelet'] = wide(read_pointer(d))
                return write_text(a, wide(c) % (fields['wavelet'], read_pointer(d + 8) & 0xffffffff,
                                                read_pointer(d + 16) & 0xffff))
            if 'cache command' in wide(c):
                return write_text(a, wide(c) % (read_pointer(d) & 0xffffffff,
                                                read_pointer(d + 8) & 0xffff, wide(read_pointer(d + 16))))
            if 'could not write surface' in wide(c):
                args = tuple(read_pointer(d + i * 8) & 0xffffffff for i in range(8))
                args += (wide(read_pointer(d + 64)), wide(read_pointer(d + 72)))
                return write_text(a, wide(c).replace('%lu', '%d') % args)
            if 'rejected update' in wide(c):
                return write_text(a, wide(c) % (wide(read_pointer(d)), read_pointer(d + 8) & 0xffffffff,
                                                read_pointer(d + 16) & 0xffffffff))
            if fault and ('rejected' in wide(c) or 'server ended' in wide(c)):
                return write_text(a, wide(c) % (wide(read_pointer(d)), read_pointer(d + 8) & 0xffffffff))
            if wide(c) == '[%s]:%ld':
                return write_text(a, '[%s]:%d' % (wide(read_pointer(d)), read_pointer(d + 8) & 0xffffffff))
            if wide(c) in ('TERMSRV/%s', '%s%s%s'):
                fmt = wide(c)
                return write_text(a, fmt % tuple(wide(read_pointer(d + 8 * i))
                                                 for i in range(fmt.count('%s'))))
            if bytes(m.mem_read(c, 8)) == '%ld\0'.encode('utf-16le'):
                number = str(read_pointer(d) & 0xffffffff)
                m.mem_write(a, (number + '\0').encode('utf-16le'))
                return len(number)
            m.mem_write(a, bytes(2))
            return 0
        if name == 'CreateThread':
            assert m.mem_read(prompt[1], 16) == bytes(16)
            thread.extend([c, d])
            return 16
        if name == 'WaitForSingleObject':
            return 0 if a == 16 else 258
        if name == 'WideCharToMultiByte':
            value = (wide(c) + '\0').encode('ascii')
            assert len(value) <= arg(6)
            m.mem_write(arg(5), value)
            return len(value)
        if name == 'GetAddrInfoW':
            if dialog == 'dns':
                return 11001
            assert bytes(m.mem_read(b, 10)) == '3399\0'.encode('utf-16le')
            address = alloc(64)
            four(address + 4, 2)
            put(d, address)
            return 0
        if name == 'HeapAlloc':
            address = alloc(c)
            if enhanced and c == 1600 * 128 * 4:
                fields.setdefault('surfaces', []).append(address)
            return address
        if name == 'send':
            chunk = min(11, c)
            sent.extend(m.mem_read(b, chunk))
            return chunk
        if name == 'recv':
            chunk = min(7 if calls[name] < 6 else 77, c, len(received))
            if chunk:
                m.mem_write(b, bytes(received[:chunk]))
                del received[:chunk]
            return chunk
        if name == 'AcquireCredentialsHandleW':
            if calls[name] == 1:
                assert wide(b).lower() == 'credssp'
                assert read_pointer(arg(5)) & 0xffffffff == 50
                identity = read_pointer(arg(5) + 16)
                domain = read_pointer(identity + 16)
                expected = 'tester@example.test' if dialog == 'upn' else 'tester'
                assert wide(read_pointer(identity)) == expected
                assert read_pointer(identity + 8) & 0xffffffff == len(expected)
                length = read_pointer(identity + 24) & 0xffffffff
                assert (m.mem_read(domain, length * 2).decode('utf-16le') if length else '') == (
                    'LAB' if dialog == 'domain' else '' if dialog == 'upn' else 'sample')
                assert wide(read_pointer(identity + 32)) == 'fixture'
            put(arg(8), 123)
            put(arg(8) + 8, 0)
            return 0
        if name == 'InitializeSecurityContextW':
            assert wide(c) == ('sample' if protocol == 1 else 'TERMSRV/sample')
            if protocol != 1:
                assert d & 1 and bool(d & 2) == (not interactive)
            if proof == 'mutual' and fields.get('result') == 6:
                assert 'RegSetValueExW' not in calls
                return 0x80090363
            put(arg(9), 456)
            put(arg(9) + 8, 0)
            out = read_pointer(arg(10) + 8)
            if not b:
                four(out, 2)
                m.mem_write(read_pointer(out + 8), b'hi')
                return 0x90312
            inp = read_pointer(arg(7) + 8)
            size = read_pointer(inp) & 0xffffffff
            if size < 3:
                return 0x80090318
            if size > 3:
                four(inp + 16, size - 3)
                four(inp + 20, 5)
            four(out, 0)
            return 0x90312 if extra_round and not fields.get('result') else 0
        if name == 'QueryContextAttributesW':
            if b == 0x53:
                if calls['InitializeSecurityContextW'] == 1:
                    return 0x80090301
                if reject == 'query':
                    return 0x80090302
                peer = alloc(128)
                put(c, peer)
                if proof:
                    put(peer + 8, peer + 64)
                    four(peer + 16, len(der))
                    changed = proof == 'swapped' and fields.get('result') == 6
                    m.mem_write(peer + 64, b'X' + der[1:] if changed else der)
            elif b == 4:
                four(c + 8, 16384)
            else:
                raise Exception('query', b)
            return 0
        if name == 'CertOpenStore':
            assert a == 2
            return 91
        if name == 'CertAddCertificateContextToStore':
            assert a == 91 and c == 1
            return 1
        if name == 'CertCreateCertificateChainEngine':
            assert read_pointer(a + 64) == 91
            put(b, 92)
            return 1
        if name in ('CertFreeCertificateChainEngine', 'CertCloseStore'):
            return 1
        if name == 'CertGetCertificateChain':
            if reject == 'chain':
                return 0
            chain = alloc(192)
            put(arg(8), chain)
            if proof and not a:
                four(chain + 4, 0x20)
                four(chain + 12, 1)
                put(chain + 16, chain + 48)
                put(chain + 48, chain + 64)
                four(chain + 76, 1)
                put(chain + 80, chain + 112)
                put(chain + 112, chain + 128)
                four(chain + 148, 8)
            elif proof:
                assert a == 92
            return 1
        if name == 'CertVerifyCertificateChainPolicy':
            if proof and calls[name] == 1:
                four(d + 4, 0x800b0109)
                return 1
            if reject == 'policy':
                return 0
            if reject and proof not in refused_cert and proof not in ('missing', 'mutual', 'swapped'):
                four(d + 4, reject)
            return 1
        if name == 'EncryptMessage':
            return 0
        if name == 'DecryptMessage':
            ptr = read_pointer(b + 8)
            size = read_pointer(ptr) & 0xffffffff
            if size < 4 and received:
                return 0x80090318
            size2 = min(size, 51)
            if size > size2:
                four(ptr, size2)
                four(ptr + 16, size - size2)
                four(ptr + 20, 5)
            return 0
        if name == 'memmove':
            m.mem_write(a, bytes(m.mem_read(b, c)))
            return a
        raise Exception(name)

    def dispatch(m, addr, size, data):
        if dialog and addr == stub + 10:
            return
        name = names[addr]
        (a, b, c, d) = [m.reg_read(r) for r in regs]
        v = 0
        if name == '__chkstk':
            return
        if name.startswith('??2'):
            v = alloc(a)
        elif name.startswith('??3') or name in ['free', 'SysFreeString']:
            pass
        elif name == 'memcmp':
            v = int(m.mem_read(a, c) != m.mem_read(b, c))
        elif name == 'memset':
            m.mem_write(a, bytes([b & 255]) * c)
            v = a
        elif name == 'memcpy':
            m.mem_write(a, bytes(m.mem_read(b, c)))
            v = a
        elif name == 'SysStringLen':
            v = read_pointer(a - 4) & 0xffffffff if a else 0
            v //= 2
        elif name in ('lstrlenW', 'wcslen'):
            while m.mem_read(a + 2 * v, 2) != b'\x00\x00':
                v += 1
        elif name in ['SysAllocString', 'SysAllocStringLen']:
            if name == 'SysAllocString':
                b = 0
                while m.mem_read(a + 2 * b, 2) != b'\x00\x00':
                    b += 1
            v = alloc(2 * b + 8) + 4
            m.mem_write(v - 4, struct.pack('<I', 2 * b) + bytes(m.mem_read(a, 2 * b)) + b'\x00\x00')
        else:
            v = fake(name, a, b, c, d)
        m.reg_write(UC_X86_REG_RAX, v)
    m.hook_add(u.UC_HOOK_CODE, dispatch, begin=0x210000, end=0x21ffff)

    def call(a, *args, sp=0x1ff008):
        m.reg_write(UC_X86_REG_RSP, sp)
        put(sp, 0x200000)
        for (i, x) in enumerate(args):
            if i < 4:
                m.reg_write(regs[i], x)
            else:
                put(sp + 8 * (i + 1), x)
        budget = 400000000 if rfx else 60000000 if enhanced else 12000000
        m.emu_start(a, 0x200000, count=budget)
        if modal:
            handler, data = modal
            modal.clear()
            saved = m.context_save()
            call(handler, 55, 0x110, 0, data, sp=0x16f008)
            if proof:
                assert fields[102] == 'sample' and fields[103] == 'sample.test' and fields['focus'] == 7
                assert ('changed' in fields.get(104, '')) == (proof == 'changed')
                assert call(handler, 55, 0x111, 106, 0, sp=0x16f008) == 1
                assert calls.get('CryptUIDlgViewCertificateW') == 1 and 'result' not in fields
                assert ('EnableWindow' in calls) == (proof == 'public')
                button = 7 if proof in refused_cert else 6
            else:
                assert fields[101] == 'tester' and fields[102] == '' and fields[103] == 'sample'
                assert fields['focus'] == 102 and 'ShowWindow' in calls
                fields[101] = {'domain': r'LAB\tester', 'upn': 'tester@example.test'}.get(dialog, 'tester')
                fields[102] = 'fixture'
                button = 2 if dialog == 'cancel' else 1
            message = 0x10 if proof == 'close' else 0x111
            assert call(handler, 55, message, 2 if proof == 'cancel' else button, 0, sp=0x16f008) == 1
            assert fields['result'] == button
            m.context_restore(saved)
            m.reg_write(UC_X86_REG_RAX, button)
            stack = m.reg_read(UC_X86_REG_RSP)
            m.reg_write(UC_X86_REG_RSP, stack + 8)
            m.emu_start(read_pointer(stack), 0x200000, count=budget)
        assert m.reg_read(UC_X86_REG_RIP) == 0x200000
        return m.reg_read(UC_X86_REG_RAX) & 0xffffffff

    def method(obj, n, *args):
        return call(read_pointer(read_pointer(obj) + 8 * n), obj, *args)
    exports = {e.name.decode(): base + e.address for e in p.DIRECTORY_ENTRY_EXPORT.symbols}

    def dll(n, *args):
        return call(exports[n], *args)
    ret = alloc(16)
    cls = guid('7cacbd7b-0d99-468f-ac33-22e495c0afe5')
    factory = guid('00000001-0000-0000-C000-000000000046')
    client = guid('92b4a539-7115-4b7c-a5a9-e5d9efc2780a')
    assert dll('DllCanUnloadNow') == 0 and dll('DllGetTscCtlVer') == 26100
    assert dll('DllGetClassObject', client, factory, ret) == 0x80040111
    assert dll('DllGetClassObject', cls, factory, ret) == 0
    f = read_pointer(ret)
    assert dll('DllCanUnloadNow') == 1
    assert method(f, 3, f, client, ret) == 0x80040110
    assert method(f, 3, 0, client, ret) == 0
    o = read_pointer(ret)
    assert method(f, 2) == 0 and dll('DllCanUnloadNow') == 1
    assert method(o, 33) == 0x80070057
    assert method(o, 17, ret) == 0 and read_pointer(ret) & 65535 == 0
    assert method(o, 18, 1024) == 0 and method(o, 19, ret) == 0 and (read_pointer(ret) & 0xffffffff == 1024)
    assert method(o, 39, ret) == 0
    advanced = read_pointer(ret)
    params, variant, named, iid = alloc(24), alloc(24), alloc(8), alloc(16)
    m.mem_write(params, struct.pack('<QQII', variant, named, 1, 1))
    m.mem_write(named, struct.pack('<i', -3))
    for port in (0, 65536, 3399):
        m.mem_write(variant, struct.pack('<H6xI', 3, port))
        status = method(advanced, 6, 108, iid, 0, 4, params, 0, 0, 0)
        assert status == (0 if port == 3399 else 0x80070057)
    for level in (0, 3, 2 if interactive else 1):
        m.mem_write(variant, struct.pack('<H6xI', 3, level))
        status = method(advanced, 6, 212, iid, 0, 4, params, 0, 0, 0)
        assert status == (0 if level in (1, 2) else 0x80070057)
    m.mem_write(variant, struct.pack('<H6xh', 11, -1))
    assert method(advanced, 6, 227, iid, 0, 4, params, 0, 0, 0) == 0
    if proof == 'public':
        assert method(advanced, 6, 217, iid, 0, 4, params, 0, 0, 0) == 0
    assert method(advanced, 2) == 1
    s = alloc(64)
    m.mem_write(s, b'\x0c\x00\x00\x00' + 'sample'.encode('utf-16le'))
    assert method(o, 7, s + 4) == 0
    assert method(o, 8, ret) == 0
    assert bytes(m.mem_read(read_pointer(ret), 12)) == 'sample'.encode('utf-16le')
    for iid in [
        '00000112-0000-0000-c000-000000000046',
        '00000113-0000-0000-c000-000000000046',
        '00000117-0000-0000-c000-000000000046',
        '00000127-0000-0000-c000-000000000046',
        '7fd52380-4e07-101b-ae2d-08002b2ec713',
        'b196b284-bab4-101a-b69c-00aa00341d07',
    ]:
        assert method(o, 0, guid(iid), ret) == 0, iid
        iface = read_pointer(ret)
        assert method(iface, 0, guid('00000000-0000-0000-c000-000000000046'), ret) == 0 and read_pointer(ret) == o
        assert method(o, 2) == 2 and method(iface, 2) == 1
    if dialog == 'dns' or reject or fault:
        sink = alloc(64)
        put(sink, sink + 8)
        for slot, name in [(0, 'SinkQuery'), (1, 'SinkRef'), (2, 'SinkRef'), (6, 'SinkInvoke')]:
            addr = 0x210000 + 16 * len(names)
            names[addr] = name
            m.mem_write(addr, b'\xc3')
            put(sink + 8 * (slot + 1), addr)
        assert method(o, 0, guid('b196b284-bab4-101a-b69c-00aa00341d07'), ret) == 0
        container = read_pointer(ret)
        assert method(container, 4, guid('336d5562-efa8-482e-8cb3-c5c0fc7a7db6'), ret) == 0
        point = read_pointer(ret)
        method(container, 2)
        assert method(point, 5, sink, ret) == 0
        cookie = read_pointer(ret) & 0xffffffff
    m.mem_write(s + 4, 'tester'.encode('utf-16le'))
    assert method(o, 11, s + 4) == 0
    status = method(o, 33)
    assert calls.get('CredUIPromptForCredentialsW') == 1 and 'CredWriteW' not in calls
    if dialog in ('cancel', 'error'):
        assert status == (0x800704c7 if dialog == 'cancel' else 0x80070716)
        assert not thread and 'AcquireCredentialsHandleW' not in calls
        assert method(o, 2) == 0 and dll('DllCanUnloadNow') == 0
        return
    assert status == 0
    assert thread
    assert call(*thread) == 0
    if proof == 'strict':
        assert 'DialogBoxParamW' not in calls and 'CertOpenStore' not in calls
    elif proof:
        assert calls.get('CertCloseStore') == calls.get('CertFreeCertificateChainEngine') == 1
        if proof in ('local', 'swapped'):
            assert calls.get('CertFreeCertificateContext') == 2 and fields['result'] == 6
        assert calls.get('DialogBoxParamW', 0) == (0 if proof in ('wrongname', 'saved') else 1)
        assert calls.get('RegSetValueExW', 0) == int(proof in ('remember', 'changed'))
    if fault:
        assert call(window[0xfffffffc], 1, 0x113, 1, 0) == 0
        if fault in ('desktop', 'channel', 'logout', 'bitmap', 'cache'):
            assert events == [(1, None), (2, None)]
            assert call(window[0xfffffffc], 1, 0x113, 1, 0) == 0
            if fault == 'logout':
                assert events[2:] == [(4, 4)] and 'published' not in fields
            else:
                assert events[2:] == [(10, 0x8007000d), (4, 4)] and not fields['published']
                if fault == 'cache':
                    assert 'cache command 0x8 failed at slot 7' in fields['detail']
                    assert 'cache is empty' in fields['detail']
                elif fault == 'bitmap':
                    assert 'surface 1 (codec 0x8, format 0x21, 30 bytes)' in fields['detail']
                    assert '(0, 0) to (2, 2)' in fields['detail']
                    assert 'residual runs' in fields['detail']
                else:
                    assert ('Fast path' if fault == 'desktop' else 'drdynvc') in fields['detail']
            assert method(point, 6, cookie) == 0 and method(point, 2) == 1
            assert method(o, 2) == 0 and dll('DllCanUnloadNow') == 0
            return
        code = {'server': 0x800704d4, 'packet': 0x8007000d, 'capabilities': 0x80070032}[fault]
        assert events == [(1, None), (10, code), (4, 4)] and not fields['published']
        if fault == 'capabilities':
            assert 'Confirm Active' in fields['detail'] and '0x000010EA' in fields['detail']
        else:
            assert 'Demand Active' in fields['detail']
            assert ('0x000010C9' if fault == 'server' else '92 bytes') in fields['detail']
        assert method(point, 6, cookie) == 0 and method(point, 2) == 1
        assert method(o, 2) == 0 and dll('DllCanUnloadNow') == 0
        return
    if dialog == 'dns':
        assert call(window[0xfffffffc], 1, 0x113, 1, 0) == 0
        assert events == [(1, None), (10, 0x80072af9), (4, 4)]
        assert 'socket' not in calls and calls['FreeCredentialsHandle'] == 1
        assert method(point, 6, cookie) == 0 and method(point, 2) == 1
        assert method(o, 2) == 0 and dll('DllCanUnloadNow') == 0
        return
    assert calls.get('DeleteSecurityContext') == 1 and calls.get('FreeCredentialsHandle') == (2 if protocol == 1 else 1)
    refused = exchange in ('bad', 'altered', 'scope')
    if refused:
        assert received and 'RegSetValueExW' not in calls and 'CryptEncrypt' in calls
    elif reject:
        assert len(sent) == 21 and 'EncryptMessage' not in calls
    else:
        assert struct.pack('<HHII', 0xc004, 12, 2, 0) in sent
        start = sent.index(b'MSTSC\0') - 31
        length = int.from_bytes(sent[start + 2:start + 4], 'big')
        packet = sent[start:start + length]
        assert length == (479 if enhanced else 459)
        assert struct.unpack_from('>H', packet, 13)[0] == (0x8000 | (length - 15))
        assert struct.unpack_from('<HH', packet, 15) == (length - 15, 0x13)
        assert struct.unpack_from('<HHH', packet, 25) == (1002, 6, length - 37)
        count = struct.unpack_from('<H', packet, 37)[0]
        pos, caps = 41, {}
        for _ in range(count):
            kind, size = struct.unpack_from('<HH', packet, pos)
            assert kind not in caps and 4 <= size <= length - pos
            caps[kind] = packet[pos:pos + size]
            pos += size
        assert pos == length and count == (18 if enhanced else 16)
        assert {1, 2, 3, 4, 8, 12, 13, 15, 16, 17, 20} <= caps.keys()
        assert caps[3][34] & 0x0a == 0x0a and caps[1][14] & 5 == 5
        if enhanced:
            assert caps[28] == struct.pack('<HHII', 28, 12, 0x52, 0)
        assert not received and sent[-20:] == bytes([13, 0, 0, 0, 20, 0, 0, 0, 0, 0, 0, 0, 7, 0, 0, 0, 1, 0, 0, 0]), fields.get('wavelet')
    if enhanced and not reject:
        surface = fields['surfaces'][0]
        assert m.mem_read(surface, 4) == bytes.fromhex('91 91 91 00')
        if rfx:
            assert m.mem_read(surface + (127 * 1600 + 1023) * 4, 4) == bytes.fromhex('80 80 80 00')
            decoded = b''.join(m.mem_read(surface + (row * 1600 + 64) * 4, 256) for row in range(64))
        assert b'\x30\x02' + struct.pack('<HIIIH', 2, 16, 3, 0x10001, 10) in sent
        assert struct.pack('<HHI', 26, 8, 1048576) in sent
    if exchange and not refused:
        assert calls.get('RegSetValueExW') == 1
        assert ('CryptUnprotectData' in calls) == (exchange == 'cached')
        assert sent.count(bytes([0x12 if exchange == 'cached' else 0x13, 0x83])) == 2
    if not reject and not refused:
        assert call(window[0xfffffffc], 1, 0x113, 1, 0) == 0
        assert method(o, 17, ret) == 0 and read_pointer(ret) & 65535 == 1
    assert call(window[0xfffffffc], 1, 0x113, 1, 0) == 0
    if reject:
        expected = {'chain': 0x80070057, 'policy': 0x80090327, 'query': 0x80090302}
        if proof in refused_cert:
            assert events == [(1, None), (4, 1)]
        else:
            assert events == [(1, None), (10, expected.get(reject, reject)), (4, 4)]
        assert method(point, 6, cookie) == 0 and method(point, 2) == 1
    assert method(o, 2) == 0 and dll('DllCanUnloadNow') == 0
    if rfx:
        return decoded


def check_reference_tile(path):
    """Use MS-RDPRFX section 4.2.4 when the local specification is available."""
    text = path.read_text(encoding='utf8', errors='replace')

    def dump(start, stop):
        data = bytearray()
        offset = text.index(start)
        for row in text[offset:text.index(stop, offset)].splitlines():
            match = re.match(r'^\s*([0-9A-Fa-f]{8})\s+((?:[\da-fA-F]{2}\s+){0,15}[\da-fA-F]{2})\b', row)
            if match:
                assert int(match[1], 16) == len(data)
                data.extend(bytes.fromhex(match[2]))
        return data

    header = dump('The following is an annotated network capture of the Encode Header Messages',
                  'TS_RFX_SYNC message')
    frame = dump('00000000 c4 cc 0e 00', 'TS_RFX_FRAME_BEGIN message')
    tile = dump('00000000 c7 cc 3e 0b', 'TS_RFX_TILESET message (section 4.2.4.1)')
    assert (len(header), len(frame), len(tile)) == (47, 1030, 2878)
    actual = run(8, False, rfx=header + frame[:37] + tile + frame[-8:])
    expected = bytearray()
    for row in text[text.index('00000000  00229cdf'):].splitlines():
        words = row.split()
        if len(words) >= 9 and words[0].lower() == f'{len(expected) // 4:08x}':
            expected.extend(struct.pack('<8I', *(int(word, 16) for word in words[1:9])))
        if len(expected) == 16384:
            break
    assert len(expected) == len(actual) == 16384
    assert max(abs(a - b) for a, b in zip(actual, expected)) <= 1
    print('RemoteFX reference tile passed within one level per color channel')


if __name__ == '__main__':
    if not __debug__:
        raise RuntimeError('Assertions must be enabled')
    check_packets('mstsc_settings.exe', b'SettingsTests')
    check_packets('mstsc_settings.exe', b'FileTests')
    check_packets('mstscax_protocol.exe', b'ProtocolTests')
    check_packets('mstscax_media.exe', b'MediaTests')
    check_packets('mstscax_media.exe', b'DecodeFrame')
    spec = Path(__file__).resolve().parents[4] / 'Reference/RemoteDesktop/RfxSpec/rfx.txt'
    if spec.is_file():
        check_reference_tile(spec)
    for protocol in (1, 2, 8):
        run(protocol, False)
        for failure in (0x800b0109, 0x800b010f, 0x800b0101, 'query', 'chain', 'policy'):
            run(protocol, failure)
    print('TLS and CredSSP certificate error reporting checks passed')
    for fault in ('packet', 'server', 'capabilities', 'desktop', 'channel', 'logout', 'bitmap', 'cache'):
        run(2, False, fault=fault)
    for proof in ('once', 'remember', 'saved', 'changed', 'malformed', 'public'):
        run(2, 0, proof=proof)
    for proof in ('cancel', 'close', 'no'):
        run(2, 0x800704c7, proof=proof)
    run(2, 0x800b010f, proof='wrongname')
    run(2, 0x800b0109, proof='missing')
    for protocol in (2, 8):
        run(protocol, 0x80090363, proof='mutual')
        run(protocol, 0x800b0109, proof='strict')
        run(protocol, 0x80090322, proof='swapped')
        run(protocol, 0, proof='local')
    print('Certificate viewer, consent, saved decision, changed certificate and public mode checks passed')
    for exchange in ('new', 'cached', 'reset', 'bad', 'altered', 'scope'):
        run(2, False, exchange)
    if (build / 'dll/win32/credui/credui.dll').is_file():
        for dialog in ('local', 'domain', 'upn', 'cancel', 'error', 'dns'):
            run(2, False, dialog=dialog)
        print('ReactOS CredUI dialog procedure and cancellation checks passed')
    print('Settings, packet, ZGFX, fast path, touch, NV12, COM and simulated media, licensing and transport checks passed')
