"""The real window, driven from outside on a desktop nobody sees: a dump dropped on the program's icon, clicks where the buttons are, the title read as
the player reads it.  try_window.py <0x1A-P3R.exe> <dump> <whole|port> [stop] [seconds the first look at the dump may take]
With "stop" the build is stopped at 30 % and begun again; then the close button is pressed in the middle of it, and answered.
USERPROFILE may name an empty folder: then there are no keys to be found."""
import ctypes as C, os, sys, time
from ctypes import wintypes as W
u, k = C.WinDLL('user32', use_last_error=True), C.WinDLL('kernel32', use_last_error=True)
exe, dump, what, stop = sys.argv[1], sys.argv[2], sys.argv[3], 'stop' in sys.argv[4:]


class Start(C.Structure):
    _fields_ = [('cb', W.DWORD), ('r', W.LPWSTR), ('desktop', W.LPWSTR), ('title', W.LPWSTR)] + [(n, W.DWORD) for n in ('x', 'y', 'xs', 'ys', 'xc', 'yc', 'fill', 'flags')] + [('show', W.WORD), ('cb2', W.WORD), ('r2', C.c_void_p), ('i', W.HANDLE), ('o', W.HANDLE), ('e', W.HANDLE)]


class Process(C.Structure):
    _fields_ = [('process', W.HANDLE), ('thread', W.HANDLE), ('pid', W.DWORD), ('tid', W.DWORD)]


u.CreateDesktopW.restype = W.HANDLE
desk = u.CreateDesktopW('p3r-try', None, None, 0, 0x10000000, None)
assert desk, C.get_last_error()
s, p = Start(), Process()
s.cb, s.desktop = C.sizeof(s), 'p3r-try'
line = C.create_unicode_buffer('"%s" "%s"' % (exe, dump))
assert k.CreateProcessW(exe, line, None, None, False, 0x4000, None, None, C.byref(s), C.byref(p)), C.get_last_error()
t0, found = time.time(), []


@C.WINFUNCTYPE(W.BOOL, W.HWND, W.LPARAM)
def each(h, _):
    n = C.create_unicode_buffer(64)
    u.GetClassNameW(h, n, 64)
    if n.value == '0x1A': found.append(h)
    return True


while not found and time.time() - t0 < 10:
    time.sleep(0.1)
    u.EnumDesktopWindows(W.HANDLE(desk), each, 0)
h = found[0]
u.GetDpiForWindow.argtypes = [W.HWND]
scale = u.GetDpiForWindow(h) / 96


def title():
    b = C.create_unicode_buffer(200)
    u.GetWindowTextW(W.HWND(h), b, 200)
    return b.value


def click(x, y):
    at = int(y * scale) << 16 | int(x * scale)
    for m, w in ((0x200, 0), (0x201, 1), (0x202, 0)): u.PostMessageW(W.HWND(h), m, w, at)


def alive(): return k.WaitForSingleObject(p.process, 0) == 0x102


def say(*a): print('%6.1f s ' % (time.time() - t0), *a, flush=True)


def percent():
    t = title()
    return int(t.split()[0]) if '%' in t else -1


say('window', hex(h), 'scale', scale, 'title', repr(title()))
time.sleep(next((float(a) for a in sys.argv[4:] if a.isdigit()), 3.5))  # the dump opens in a second, the picture settles
# where things stand in the window of 900 x 560 (app/src/scene.rs), without the row of keys
WHAT, BUILD, STOP, STAY, CLOSE = (450, 323), (450, 453), (450, 405), (415, 394), (858, 39)
if what == 'port': click(*WHAT); time.sleep(0.4)
click(*BUILD)
last, seen, hung = None, [], 0
state = 'first' if stop else 'run'
while alive() and time.time() - t0 < 3000:
    time.sleep(0.25)
    hung += u.IsHungAppWindow(W.HWND(h)) != 0
    t = title()
    if t != last:
        n = percent()
        if n < 0 or n % 10 == 0: say(repr(t))
        last = t
        seen.append(t)
    if state == 'first' and percent() >= 30: click(*STOP); say('stop'); time.sleep(2); say(repr(title())); click(*BUILD); say('build again'); state = 'close'; time.sleep(1)
    if state == 'close' and percent() >= 40:
        click(*CLOSE); time.sleep(1.5); say('close pressed; still there:', alive(), repr(title())); click(*STAY); state = 'run'; say('went on')
    if '%' not in t and seen and any('%' in x for x in seen[-3:]) and state == 'run' and t != '0x1A': break
say('last title', repr(title()), '| moments it did not answer:', hung)
if alive(): click(*CLOSE)
say('closed itself:', k.WaitForSingleObject(p.process, 8000) == 0)
u.CloseDesktop(W.HANDLE(desk))
