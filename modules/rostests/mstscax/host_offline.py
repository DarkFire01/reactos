"""Run the AMD64 host entry point and dialog with simulated imports only."""
import re
import struct
from pathlib import Path

import pefile
import unicorn as u
from unicorn.x86_const import (
    UC_X86_REG_RAX, UC_X86_REG_RCX, UC_X86_REG_RDX, UC_X86_REG_R8, UC_X86_REG_R9,
    UC_X86_REG_RIP, UC_X86_REG_RSP,
)

build = Path(__file__).resolve().parents[3] / 'output-VS-amd64'
image = pefile.PE(str(build / 'base/applications/mstsc/mstsc.exe'))
base = image.OPTIONAL_HEADER.ImageBase


def symbol(name):
    pdb = (build / 'msvc_pdb/mstsc.pdb').read_bytes()
    for match in re.finditer(name + b'\x00', pdb):
        start = match.start()
        if pdb[start - 12:start - 10] != b'\x0e\x11':
            continue
        offset, section = struct.unpack_from('<IH', pdb, start - 6)
        address = image.sections[section - 1].VirtualAddress + offset
        assert 0 < address < image.OPTIONAL_HEADER.SizeOfImage
        return base + address
    raise AssertionError(name)


def test(entry, switches, expected):
    m = u.Uc(u.UC_ARCH_X86, u.UC_MODE_64)
    m.mem_map(base, image.OPTIONAL_HEADER.SizeOfImage)
    m.mem_write(base, image.get_memory_mapped_image())
    m.mem_map(0x100000, 0x300000)
    imports = {}
    calls = []
    dialog = []
    fields = {}
    disabled = set()
    profile_text = ('\ufefffull address:s:example.test\r\nserver port:i:3390\r\n'
                    'desktopwidth:i:1600\r\ndesktopheight:i:900\r\n'
                    'administrative session:i:1\r\n').encode('utf-16le')
    regs = (UC_X86_REG_RCX, UC_X86_REG_RDX, UC_X86_REG_R8, UC_X86_REG_R9)

    def put(ptr, value):
        m.mem_write(ptr, struct.pack('<Q', value))

    def read(ptr):
        return int.from_bytes(m.mem_read(ptr, 8), 'little')

    def wide(ptr):
        end = ptr
        while m.mem_read(end, 2) != b'\0\0':
            end += 2
        return bytes(m.mem_read(ptr, end - ptr)).decode('utf-16le')

    for library in image.DIRECTORY_ENTRY_IMPORT:
        for item in library.imports:
            address = 0x300000 + len(imports) * 16
            imports[address] = item.name
            put(item.address, address)
            m.mem_write(address, b'\xc3')

    def simulate(cpu, pc, size, user):
        name = imports[pc].decode()
        a, b, c, d = (m.reg_read(reg) for reg in regs)
        sp = m.reg_read(UC_X86_REG_RSP)
        calls.append(name)
        result = 0
        if name == '__chkstk':
            return
        if name == 'CommandLineToArgvW':
            args = ['mstsc.exe'] + switches
            result = 0x310000
            m.mem_write(b, struct.pack('<I', len(args)))
            for index, arg in enumerate(args):
                ptr = 0x311000 + 1024 * index
                put(result + index * 8, ptr)
                m.mem_write(ptr, (arg + '\0').encode('utf-16le'))
        elif name in ('memmove', 'memcpy', 'memset'):
            data = bytes([b & 255]) * c if name == 'memset' else bytes(m.mem_read(b, c))
            m.mem_write(a, data)
            result = a
        elif name == 'CreateFileW':
            assert wide(a) == switches[1] and b & 0xffffffff == 0x80000000
            result = 10
        elif name == 'GetFileSizeEx':
            put(b, len(profile_text))
            result = 1
        elif name == 'ReadFile':
            assert a == 10 and c == len(profile_text)
            m.mem_write(b, profile_text)
            m.mem_write(d, struct.pack('<I', c))
            result = 1
        elif name in ('HeapFree', 'GetProcessHeap', 'CloseHandle'):
            result = 1
        elif name == 'HeapAlloc':
            assert c < 4096
            result = 0x350000
        elif name == 'wcslen':
            result = len(wide(a))
        elif name == 'wcschr':
            index = wide(a).find(chr(b & 65535))
            result = a + 2 * index if index >= 0 else 0
        elif name == 'MessageBoxW':
            assert '/v:' in wide(b)
            result = 1
        elif name == 'RegGetValueW':
            assert wide(c) == 'RemoteDesktopFolder'
            result = 2
        elif name == 'SHGetFolderPathW':
            result = 0x80004005
        elif name == 'DialogBoxParamW':
            assert b == 102
            dialog.extend((d, read(sp + 40)))
            m.emu_stop()
            return
        elif name == 'SetWindowLongPtrW':
            fields['profile'] = c
        elif name == 'GetWindowLongPtrW':
            result = fields.get('profile', 0)
        elif name == 'GetErrorInfo':
            obj = 0x234000
            put(b, obj)
            put(obj, obj + 8)
            for slot, label in ((2, b'ReleaseError'), (5, b'GetDescription')):
                addr = 0x300000 + len(imports) * 16
                imports[addr] = label
                m.mem_write(addr, b'\xc3')
                put(obj + 8 * (slot + 1), addr)
        elif name == 'GetDescription':
            put(b, 0x235000)
            m.mem_write(0x235000, 'Demand Active rejected a packet of 92 bytes.\0'.encode('utf-16le'))
        elif name in ('ReleaseError', 'SysFreeString', 'SetWindowTextW', 'SetFocus'):
            pass
        elif name == 'PostMessageW':
            fields['posted'] = (a, b, c, d)
            result = 1
        elif name == 'SetDlgItemTextW':
            fields[b] = wide(c)
        elif name in ('SetDlgItemInt', 'CheckDlgButton'):
            fields[b] = c
        elif name == 'GetDlgItem':
            result = b
        elif name == 'EnableWindow':
            if not b:
                disabled.add(a)
        elif name == '_vsnwprintf':
            fmt = wide(c)
            if fmt == '%s:%lu':
                text = wide(read(d)) + ':' + str(read(d + 8) & 0xffffffff)
            else:
                assert fmt == '%lu bit', fmt
                text = str(read(d) & 0xffffffff) + ' bit'
            m.mem_write(a, (text + '\0').encode('utf-16le'))
            result = len(text)
        elif name == 'EndDialog':
            assert b == 2
        else:
            assert name in ('LocalFree', 'GetCommandLineW', 'OleInitialize', 'OleUninitialize',
                            'GetModuleHandleW', 'LoadIconW', 'SendMessageW', 'SendDlgItemMessageW'), name
        m.reg_write(UC_X86_REG_RAX, result)

    m.hook_add(u.UC_HOOK_CODE, simulate, begin=0x300000, end=0x30ffff)

    def call(target, stack, *args):
        m.reg_write(UC_X86_REG_RSP, stack)
        put(stack, 0x320000)
        for reg, arg in zip(regs, args):
            m.reg_write(reg, arg)
        for index, arg in enumerate(args[4:], 5):
            put(stack + index * 8, arg)
        m.emu_start(target, 0x320000, count=1000000)
        return m.reg_read(UC_X86_REG_RAX) & 0xffffffff

    if expected in ('failure', 'invalid'):
        session, params, variant = 0x231000, 0x232000, 0x232100
        fields['profile'] = session
        put(params, variant)
        put(params + 16, 1)
        put(variant, 3)
        window = symbol(rb'\?WindowProc@Session@@[!-~]+')
        status = 0x8007000d if expected == 'invalid' else 0x80072af9
        if expected == 'invalid':
            assert call(window, 0x2ff008, 1, 0x8001, 2, 0) == 0
            assert 'SetFocus' in calls
        for event, value in ((10, status), (4, 4)):
            put(variant + 8, value)
            # IDispatch follows the two OLE interface pointers in ClientSite.
            assert call(entry, 0x2ff008, session + 16, event, 0, 0, 1, params, 0, 0, 0) == 0
            posted = fields.pop('posted')
            assert posted[2] == event and posted[3] & 0xffffffff == value
            assert call(window, 0x2ff008, *posted) == 0
        assert struct.pack('<I', status) in m.mem_read(session, 1024)
        if expected == 'invalid':
            assert 'Demand Active rejected a packet of 92 bytes.'.encode('utf-16le') in m.mem_read(session, 1024)
        return
    code = call(entry, 0x2ff008, base, 0, 0, 1)
    if expected == 'dialog':
        handler, profile = dialog
        saved = m.context_save()
        assert call(handler, 0x1ff008, 1, 0x110, 0, profile) == 1
        if '/edit' in switches:
            assert fields[201] == 'example.test:3390' and fields[202] == ''
            assert fields[203] == 1600 and fields[204] == 900 and fields[207] == 1
            assert fields[212] == switches[1] and 209 not in disabled
        else:
            assert fields[201] == fields[202] == ''
            assert fields[203] == (1366 if switches else 1024) and fields[204] == 768
        if '/public' in switches:
            assert {209, 210} <= disabled and 'RegGetValueW' not in calls
        assert call(handler, 0x1ff008, 1, 0x111, 2, 0) == 1
        assert 'EndDialog' in calls
        m.context_restore(saved)
        m.reg_write(UC_X86_REG_RAX, 2)
        stack = m.reg_read(UC_X86_REG_RSP)
        m.reg_write(UC_X86_REG_RSP, stack + 8)
        m.emu_start(read(stack), 0x320000, count=1000000)
        assert 'OleUninitialize' in calls
    else:
        assert 'MessageBoxW' in calls and code == expected
    assert m.reg_read(UC_X86_REG_RIP) == 0x320000


def check_packaging():
    boot = build / 'boot'
    packages = boot / 'bootdata/packages'
    cabinet = (packages / 'reactos.dff.Debug.dyn').read_text().lower().splitlines()
    setup = (boot / 'bootdata/txtsetup.sif').read_text(errors='replace').lower()
    assert re.search(r'(?m)^2\s*=\s*system32\s*$', setup)
    assert re.search(r'(?m)^cabinet\s*=\s*reactos\.cab\s*$', setup)
    paths = {
        'mstsc.exe': build / 'base/applications/mstsc/mstsc.exe',
        'mstscax.dll': build / 'dll/win32/mstscax/mstscax.dll',
    }
    for name, path in paths.items():
        assert cabinet.count(f'"{path.as_posix().lower()}" 2') == 1, name
        assert not re.search(rf'(?m)^{re.escape(name)}\s*=', setup), name
    for medium in ('bootcd', 'livecd'):
        entries = (boot / f'{medium}.Debug.lst').read_text().lower().splitlines()
        for name, path in paths.items():
            dest = 'reactos/system32/' + name
            assert [line for line in entries if line.startswith(dest + '=')] == [
                dest + '=' + path.as_posix().lower()
            ]
        assert not any(re.search(r'/mstsc(?:ax)?_\w+\.exe=', line) for line in entries)
        assert sum('/communications/remote desktop connection.lnk=' in line for line in entries) == 1
    registry = (build.parent / 'boot/bootdata/hivecls.inf').read_text(errors='replace').lower()
    assert r'hkcr,".rdp","",0x00000000,"rdpfile"' in registry
    for verb, option in [('open', ''), ('edit', '/edit ')]:
        assert (rf'hkcr,"rdpfile\shell\{verb}\command","",0x00020000,'
                rf'"%systemroot%\system32\mstsc.exe {option}""%1"""') in registry
    inf = (build.parent / 'media/inf/syssetup.inf').read_text(errors='replace').lower()
    controls = inf.split('[olecontroldlls]', 1)[1].split('[', 1)[0]
    assert controls.splitlines().count('11,,mstscax.dll,1') == 1
    print('Remote Desktop packaging, shortcut, file associations and registration passed')


if __name__ == '__main__':
    if not __debug__:
        raise RuntimeError('Assertions must be enabled')
    entry = symbol(b'wWinMain')
    check_packaging()
    test(symbol(rb'\?Invoke@Session@@[!-~]+'), [], 'failure')
    test(symbol(rb'\?Invoke@Session@@[!-~]+'), [], 'invalid')
    test(entry, ['/?'], 0)
    test(entry, ['/w:0'], 1)
    test(entry, [], 'dialog')
    test(entry, ['/edit', r'C:\Connection Files\example.rdp'], 'dialog')
    test(entry, ['/public', '/w:1366'], 'dialog')
    print('Host help, invalid option, dialog initialization, profile editing, public mode and cancellation passed')

