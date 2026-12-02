"""Real desktop regression for shared rounded controls and terminal mouse input.

Only read-only Win32 queries inspect state. User actions use system mouse events
and SendInput; screen evidence uses DesktopActions' desktop BitBlt, never
PrintWindow. Run in the dedicated account used by scripts/smoke-ui.ps1.
"""
import argparse
import base64
import contextlib
import ctypes as c
from ctypes import wintypes as w
import datetime
import hashlib
import json
import os
from pathlib import Path
import queue
import re
import sys
import time
import traceback
import uuid

from desktop_user_actions import DesktopActions, POINT, RECT, require


class ComboInfo(c.Structure):
    _fields_ = [('size', w.DWORD), ('item', RECT), ('button', RECT),
                ('button_state', w.DWORD), ('combo', w.HWND),
                ('edit', w.HWND), ('list', w.HWND)]


class GuiThreadInfo(c.Structure):
    _fields_ = [('size', w.DWORD), ('flags', w.DWORD), ('active', w.HWND),
                ('focus', w.HWND), ('capture', w.HWND), ('menu_owner', w.HWND),
                ('move_size', w.HWND), ('caret', w.HWND), ('caret_rect', RECT)]


class MouseInput(c.Structure):
    _fields_ = [('dx', w.LONG), ('dy', w.LONG), ('data', w.DWORD),
                ('flags', w.DWORD), ('time', w.DWORD), ('extra', c.c_size_t)]


class KeyboardInput(c.Structure):
    _fields_ = [('vk', w.WORD), ('scan', w.WORD), ('flags', w.DWORD),
                ('time', w.DWORD), ('extra', c.c_size_t)]


class InputData(c.Union):
    _fields_ = [('mouse', MouseInput), ('key', KeyboardInput)]


class Input(c.Structure):
    _fields_ = [('type', w.DWORD), ('data', InputData)]


class GlobalActions(DesktopActions):
    def __init__(self, args):
        super().__init__(args)
        self.kernel = c.WinDLL('kernel32', use_last_error=True)
        self.report['scope'] = ('Actual production controls/terminal; no physical serial, power, '
                                'SSH server, Chinese IME or unmeasured DPI assertion')
        self.report['input'] = 'SetCursorPos + mouse_event and SendInput keyboard; read-only native state queries'
        self.report['checks'] = []
        self.report['clipboard_observations'] = []
        self.report['websocket_events'] = []
        self.report['files'] = []
        self.report['skipped_controls'] = []
        self.report['dialog_presentation'] = []
        self.report['save_dialog_controls'] = []
        self.raw = bytearray()
        self._declare_extra()
        require(c.sizeof(Input) == (40 if c.sizeof(c.c_void_p) == 8 else 28),
                'SendInput ABI layout does not match Windows pointer width')
        self.report['input_structure_bytes'] = c.sizeof(Input)
        pid = w.DWORD()
        self.thread = self.user.GetWindowThreadProcessId(self.window, c.byref(pid))
        require(pid.value == args.pid, 'Main HWND does not belong to requested production PID')
        dc = self.user.GetDC(self.window)
        try:
            self.report['device_caps_dpi'] = self.gdi.GetDeviceCaps(dc, 88)
        finally:
            self.user.ReleaseDC(self.window, dc)
        self.report['unverified_dpi_percent'] = [n for n in (100, 125, 150, 200)
                                                if self.dpi != round(n * 96 / 100)]

    def _declare_extra(self):
        declarations = {
            'GetComboBoxInfo': ((w.HWND, c.POINTER(ComboInfo)), w.BOOL),
            'GetClassNameW': ((w.HWND, w.LPWSTR, c.c_int), c.c_int),
            'GetWindowRgn': ((w.HWND, w.HRGN), c.c_int),
            'GetGUIThreadInfo': ((w.DWORD, c.POINTER(GuiThreadInfo)), w.BOOL),
            'GetWindow': ((w.HWND, w.UINT), w.HWND),
            'GetParent': ((w.HWND,), w.HWND),
            'IsChild': ((w.HWND, w.HWND), w.BOOL),
            'GetUpdateRect': ((w.HWND, c.POINTER(RECT), w.BOOL), w.BOOL),
            'GetWindowLongPtrW': ((w.HWND, c.c_int), c.c_ssize_t),
            'FindWindowW': ((w.LPCWSTR, w.LPCWSTR), w.HWND),
            'SendInput': ((w.UINT, c.POINTER(Input), c.c_int), w.UINT),
            'OpenClipboard': ((w.HWND,), w.BOOL),
            'CloseClipboard': ((), w.BOOL),
            'EmptyClipboard': ((), w.BOOL),
            'GetClipboardData': ((w.UINT,), w.HANDLE),
            'SetClipboardData': ((w.UINT, w.HANDLE), w.HANDLE),
            'GetClipboardSequenceNumber': ((), w.DWORD),
            'IsClipboardFormatAvailable': ((w.UINT,), w.BOOL),
        }
        for name, (arguments, result) in declarations.items():
            function = getattr(self.user, name)
            function.argtypes, function.restype = arguments, result
        for name, arguments, result in (
                ('GlobalAlloc', (w.UINT, c.c_size_t), w.HGLOBAL),
                ('GlobalLock', (w.HGLOBAL,), c.c_void_p),
                ('GlobalUnlock', (w.HGLOBAL,), w.BOOL),
                ('GlobalFree', (w.HGLOBAL,), w.HGLOBAL)):
            function = getattr(self.kernel, name)
            function.argtypes, function.restype = arguments, result
        self.user.EnumWindows.argtypes = (self.enum_callback, w.LPARAM)
        self.user.EnumWindows.restype = w.BOOL
        self.gdi.CreateRectRgn.argtypes = (c.c_int, c.c_int, c.c_int, c.c_int)
        self.gdi.CreateRectRgn.restype = w.HRGN
        self.gdi.PtInRegion.argtypes = (w.HRGN, c.c_int, c.c_int)
        self.gdi.PtInRegion.restype = w.BOOL
        self.dwm = None
        with contextlib.suppress(OSError, AttributeError):
            dwm = c.WinDLL('dwmapi', use_last_error=True)
            dwm.DwmIsCompositionEnabled.argtypes = (c.POINTER(w.BOOL),)
            dwm.DwmIsCompositionEnabled.restype = c.c_long
            dwm.DwmFlush.argtypes = ()
            dwm.DwmFlush.restype = c.c_long
            self.dwm = dwm

    def query(self, window, message, wp=0, lp=0):
        result = c.c_size_t()
        require(self.user.SendMessageTimeoutW(window, message, wp, lp, 2, 2000, c.byref(result)),
                'Read-only state query timed out: ' + hex(message))
        return c.c_ssize_t(result.value).value

    def native_control_text(self, window):
        # GetWindowTextW does not reliably retrieve another process's Edit
        # contents. WM_GETTEXT is a system message: Windows marshals its buffer
        # across processes, and this query never changes the control.
        length = self.query(window, 0x0e)  # WM_GETTEXTLENGTH
        require(0 <= length <= 32768, 'Native control text exceeds observation bound')
        buffer = c.create_unicode_buffer(length + 1)
        self.query(window, 0x0d, len(buffer), c.addressof(buffer))  # WM_GETTEXT
        return buffer.value

    @staticmethod
    def wait(predicate, description, timeout=5):
        deadline = time.monotonic() + timeout
        while not predicate():
            require(time.monotonic() < deadline, 'Timed out: ' + description)
            time.sleep(.01)

    def check(self, name, **observations):
        self.report['checks'].append({'name': name, 'status': 'PASS', **observations})

    def key(self, vk, unicode_character=None):
        require(self.user.GetForegroundWindow() in (self.window, self.args.root),
                'Keyboard input target is no longer foreground')
        events = (Input * 2)()
        events[0].type = events[1].type = 1
        if unicode_character is not None:
            events[0].data.key.scan = events[1].data.key.scan = ord(unicode_character)
            events[0].data.key.flags, events[1].data.key.flags = 4, 6
        else:
            events[0].data.key.vk = events[1].data.key.vk = vk
            flag = 1 if vk in (0x21, 0x22, 0x23, 0x24, 0x25, 0x26, 0x27, 0x28, 0x2d, 0x2e, 0x5d) else 0
            events[0].data.key.flags, events[1].data.key.flags = flag, flag | 2
        require(self.user.SendInput(2, events, c.sizeof(Input)) == 2, 'SendInput rejected keyboard input')
        self.trace.append({**self.timestamp(), 'event': 'key', 'vk': vk, 'character': unicode_character})
        time.sleep(.015)

    def chord(self, modifier, vk):
        require(self.user.GetForegroundWindow() in (self.window, self.args.root),
                'Keyboard chord target is no longer foreground')
        events = (Input * 4)()
        for event, code, flags in zip(events, (modifier, vk, vk, modifier), (0, 0, 2, 2)):
            event.type = 1
            event.data.key.vk, event.data.key.flags = code, flags
        require(self.user.SendInput(4, events, c.sizeof(Input)) == 4, 'SendInput rejected keyboard chord')
        self.trace.append({**self.timestamp(), 'event': 'chord', 'modifier': modifier, 'vk': vk})
        time.sleep(.03)

    def text(self, value):
        for character in value:
            require(ord(character) <= 0xffff, 'Fixture currently uses BMP Unicode only')
            self.key(0, character)

    def command(self, value):
        self.text(value)
        self.key(0x0d)

    def focus_state(self):
        info = GuiThreadInfo()
        info.size = c.sizeof(info)
        require(self.user.GetGUIThreadInfo(self.thread, c.byref(info)), 'Cannot read actual GUI focus')
        return {'focus': int(info.focus or 0), 'foreground': int(self.user.GetForegroundWindow() or 0)}

    def reveal_power_control(self, window):
        # IsWindowVisible also returns true for children clipped by the power
        # body's viewport. Exercise its real scrollbar before hitting a field;
        # never replace a failed desktop click with SetFocus/SendMessage input.
        body = self.user.GetParent(window)
        while body:
            parent = self.user.GetParent(body)
            name = c.create_unicode_buffer(64)
            self.user.GetClassNameW(parent, name, len(name))
            if name.value == 'SerialCtlPowerPane':
                break
            body = parent
        if not body:
            return
        # Let the pane observe the previous focus before deliberately scrolling
        # away from it; its keyboard-reveal timer must not undo user scrolling.
        time.sleep(.55)
        for _ in range(40):
            view, origin = RECT(), POINT()
            require(self.user.GetClientRect(body, c.byref(view)) and
                    self.user.ClientToScreen(body, c.byref(origin)),
                    'Cannot inspect the real power scroll viewport')
            top, bottom = origin.y, origin.y + view.bottom
            bounds = self.rect(window)
            if bounds[1] >= top and bounds[3] <= bottom:
                return
            require(bounds[3] - bounds[1] <= bottom - top,
                    'Power field is taller than its available viewport')
            point = (origin.x + view.right - max(2, round(5 * self.scale)),
                     (top + bottom) // 2)
            require(self.user.WindowFromPoint(POINT(*point)) == body,
                    'Power scrollbar is covered by another control')
            self.move_mouse(point)
            delta = 120 if bounds[1] < top else -120
            self.user.mouse_event(0x800, 0, 0, c.c_uint32(delta).value, 0)
            self.trace.append({**self.timestamp(), 'event': 'mouse_wheel',
                               'delta': delta, 'purpose': 'reveal power control',
                               'id': self.user.GetDlgCtrlID(window)})
            time.sleep(.12)
            require(self.rect(window) != bounds,
                    'Actual power scrollbar input did not move the clipped field')
        raise AssertionError('Power field cannot be reached through actual scrolling')

    def click_window(self, window, point=None):
        require(self.user.IsWindowVisible(window) and self.user.IsWindowEnabled(window),
                'Actual mouse target is hidden or disabled')
        previous = self.rect(window)
        self.reveal_power_control(window)
        bounds = self.rect(window)
        if point is not None:
            point = (point[0] + bounds[0] - previous[0], point[1] + bounds[1] - previous[1])
        point = point or ((bounds[0] + bounds[2]) // 2, (bounds[1] + bounds[3]) // 2)
        require(self.user.WindowFromPoint(POINT(*point)) == window,
                'Actual mouse target is covered at ' + repr(point))
        self.click(point)
        time.sleep(.08)

    def screenshot(self, label):
        self.capture(label)
        self.flush_frames()

    def observe_dialog_presentation(self, dialog, label, anchors, timeout=5):
        """Retain first pixels, then observe real paint/presentation without redrawing.

        A visible HWND can precede its first WM_PAINT or DWM presentation. This
        observes update regions and the desktop pixels of several text controls;
        it neither calls PrintWindow/UpdateWindow nor declares flicker absent.
        """
        started = time.perf_counter()
        observation = {'dialog': int(dialog), 'label': label,
                       'start': self.timestamp(), 'samples': [],
                       'method': 'visible desktop BitBlt + GetUpdateRect(FALSE); optional DwmFlush'}
        self.report['dialog_presentation'].append(observation)
        sample_index = 0
        while True:
            require(self.user.IsWindow(dialog) and self.user.GetForegroundWindow() == dialog,
                    'Dialog disappeared or lost foreground while observing presentation')
            pending = []
            children = [dialog]
            @self.enum_callback
            def inspect(window, _):
                if self.user.IsWindowVisible(window):
                    children.append(window)
                return True
            self.user.EnumChildWindows(dialog, inspect, 0)
            for window in children:
                if self.user.GetUpdateRect(window, None, False):
                    pending.append(int(window))
            # The initial frame is deliberately captured without waiting on DWM.
            # A subsequent flush waits for composition; it cannot force app paint.
            dwm_result = None
            if sample_index and not pending and self.dwm:
                enabled = w.BOOL()
                if self.dwm.DwmIsCompositionEnabled(c.byref(enabled)) == 0 and enabled.value:
                    dwm_result = self.dwm.DwmFlush()
            self.capture(label + ('-initial' if not sample_index else '-presented-' + str(sample_index)))
            frame, raw = self.pending_pixels[-1]
            desktop_left, desktop_top, desktop_right, desktop_bottom = self.desktop_rect()
            width = frame['width']
            rendered = []
            for identifier in anchors:
                control = self.find_control(dialog, identifier)
                sample = {'id': identifier, 'hwnd': int(control or 0), 'nonuniform_pixels': False}
                if control and self.user.IsWindowVisible(control):
                    bounds = self.rect(control)
                    sample['bounds'] = bounds
                    inset = max(2, round(4 * self.scale))
                    left, top = max(desktop_left, bounds[0] + inset), max(desktop_top, bounds[1] + inset)
                    right, bottom = min(desktop_right, bounds[2] - inset), min(desktop_bottom, bounds[3] - inset)
                    colors = set()
                    for y in range(top, bottom):
                        start = ((y - desktop_top) * width + left - desktop_left) * 4
                        row = raw[start:start + max(0, right - left) * 4]
                        colors.update(row[x:x + 3] for x in range(0, len(row), 4))
                        if len(colors) > 1:
                            break
                    sample['nonuniform_pixels'] = len(colors) > 1
                rendered.append(sample)
            elapsed = round((time.perf_counter() - started) * 1000, 3)
            sample = {'frame': frame['path'], 'elapsed_ms': elapsed,
                      'pending_updates': pending, 'dwm_flush_hresult': dwm_result,
                      'anchors': rendered}
            observation['samples'].append(sample)
            # Always retain a subsequent presented frame, even when the initial
            # frame was already complete. Contrast proves visible content, not
            # that every glyph is correct; the raw frames remain review evidence.
            ready = sample_index > 0 and not pending and all(a['nonuniform_pixels'] for a in rendered)
            if not pending and all(a['nonuniform_pixels'] for a in rendered):
                observation.setdefault('first_observed_content_ms', elapsed)
            self.flush_frames()
            if ready:
                observation.update(status='PRESENTED', ready_observed_ms=elapsed,
                                   frame=frame['path'])
                return
            if time.perf_counter() - started >= timeout:
                observation.update(status='TIMEOUT')
                raise AssertionError('Dialog text controls were not visibly presented within timeout: ' + label)
            sample_index += 1
            time.sleep(.05)

    def clipboard(self):
        self.wait(lambda: self.user.OpenClipboard(self.window), 'read clipboard')
        try:
            memory = self.user.GetClipboardData(13)
            if not memory:
                return None
            pointer = self.kernel.GlobalLock(memory)
            require(pointer, 'Cannot lock clipboard data')
            try:
                return c.wstring_at(pointer)
            finally:
                self.kernel.GlobalUnlock(memory)
        finally:
            self.user.CloseClipboard()

    def set_clipboard(self, value):
        raw = (value + '\0').encode('utf-16-le')
        memory = self.kernel.GlobalAlloc(2, len(raw))
        require(memory, 'GlobalAlloc clipboard failed')
        transferred = False
        try:
            pointer = self.kernel.GlobalLock(memory)
            require(pointer, 'Cannot lock clipboard allocation')
            try:
                c.memmove(pointer, raw, len(raw))
            finally:
                self.kernel.GlobalUnlock(memory)
            self.wait(lambda: self.user.OpenClipboard(self.window), 'write fixture clipboard')
            try:
                require(self.user.EmptyClipboard(), 'Cannot empty fixture clipboard')
                require(self.user.SetClipboardData(13, memory), 'Cannot transfer clipboard allocation')
                transferred = True
            finally:
                self.user.CloseClipboard()
        finally:
            if not transferred:
                self.kernel.GlobalFree(memory)
        self.fixture_clipboard_sequence = self.user.GetClipboardSequenceNumber()

    def assert_clipboard(self, expected, label):
        before = self.fixture_clipboard_sequence
        observation = {**self.timestamp(), 'label': label, 'expected': expected,
                       'sequence_before': before, 'actual': None}
        self.report['clipboard_observations'].append(observation)
        try:
            # mouse_event queues mouse-up. Opening the clipboard immediately
            # can prevent the application's copy from opening it. Observe the
            # sequence without acquiring the clipboard until the writer acts.
            self.wait(lambda: self.user.GetClipboardSequenceNumber() != before, label)
            actual = self.clipboard()
            observation.update(actual=actual, sequence=self.user.GetClipboardSequenceNumber())
            require(actual == expected, label + ': clipboard differs; see exact observed text')
        except Exception:
            observation.update(sequence=self.user.GetClipboardSequenceNumber())
            with contextlib.suppress(Exception):
                observation['actual'] = self.clipboard()
            raise
        self.check(label, expected=expected, actual=actual)

    def combo(self, window):
        before = self.query(window, 0x147)  # CB_GETCURSEL
        count = self.query(window, 0x146)  # CB_GETCOUNT
        identifier = self.user.GetDlgCtrlID(window)
        if count <= 0:
            self.report['skipped_controls'].append({'id': identifier, 'reason': 'no available options; no hardware/resource is fabricated'})
            return
        self.reveal_power_control(window)
        bounds = self.rect(window)
        point = (bounds[2] - max(8, round(16 * self.scale)), (bounds[1] + bounds[3]) // 2)
        self.click_window(window, point)
        self.wait(lambda: self.query(window, 0x157) != 0, 'actual dropdown opens')
        info = ComboInfo()
        info.size = c.sizeof(info)
        require(self.user.GetComboBoxInfo(window, c.byref(info)), 'GetComboBoxInfo failed')
        require(self.user.IsWindowVisible(info.list), 'Native combo popup is not visible')
        popup_bounds = self.rect(info.list)
        region = self.gdi.CreateRectRgn(0, 0, 0, 0)
        require(region, 'Cannot allocate region for read-only popup inspection')
        try:
            kind = self.user.GetWindowRgn(info.list, region)
            center_inside = bool(self.gdi.PtInRegion(region, (popup_bounds[2] - popup_bounds[0]) // 2,
                                                     (popup_bounds[3] - popup_bounds[1]) // 2))
            corner_inside = bool(self.gdi.PtInRegion(region, 0, 0))
        finally:
            self.gdi.DeleteObject(region)
        require(kind != 0 and center_inside and not corner_inside,
                'Expanded dropdown does not have an actual rounded popup region')
        self.screenshot('combo-' + str(identifier) + '-opened')
        # Keyboard selects a genuinely different item where possible; native
        # selection, not merely a delivered key or visible popup, is asserted.
        target = 0 if before != 0 else min(1, count - 1)
        self.key(0x24)
        for _ in range(target):
            self.key(0x28)
        self.key(0x0d)
        self.wait(lambda: self.query(window, 0x157) == 0, 'Enter closes dropdown')
        self.wait(lambda: self.query(window, 0x147) == target, 'keyboard changes actual combo selection')
        self.check('rounded combo and actual keyboard selection', id=identifier, count=count,
                   before=before, after=target, popup_bounds=popup_bounds, rounded_region_type=kind)
        # Restore the user's original form state through actual keyboard input.
        if before >= 0 and before != target:
            time.sleep(self.user.GetDoubleClickTime() / 1000 + .02)
            # Changing the serial location can move the control before restoration.
            self.select_combo(window, before)
        self.screenshot('combo-' + str(identifier) + '-closed')

    def find_control(self, parent, identifier):
        direct = self.user.GetDlgItem(parent, identifier)
        if direct:
            return direct
        found = []
        @self.enum_callback
        def inspect(child, _):
            if self.user.GetDlgCtrlID(child) == identifier:
                found.append(child)
                return False
            return True
        self.user.EnumChildWindows(parent, inspect, 0)
        return found[0] if found else None

    def select_control_option(self):
        root = self.args.root or self.window
        require(self.args.control_id is not None and self.args.selection is not None,
                '--control-id and --selection are required for select-combo')
        window = self.find_control(root, self.args.control_id)
        require(window, 'Requested native dropdown does not exist')
        before = self.query(window, 0x147)
        self.select_combo(window, self.args.selection)
        self.check('actual mouse and keyboard choose dropdown option',
                   id=self.args.control_id, before=before, after=self.args.selection)
        self.screenshot('selected-combo-' + str(self.args.control_id))

    def controls(self):
        root = self.args.root or self.window
        require(self.user.IsWindowVisible(root), 'Requested dialog/pane is not visible')
        children = []
        @self.enum_callback
        def inspect(window, _):
            name = c.create_unicode_buffer(64)
            self.user.GetClassNameW(window, name, len(name))
            if name.value.lower() == 'combobox':
                children.append(window)
            return True
        self.user.EnumChildWindows(root, inspect, 0)
        for window in children:
            if not self.user.IsWindowVisible(window) or not self.user.IsWindowEnabled(window):
                self.report['skipped_controls'].append({'id': self.user.GetDlgCtrlID(window),
                    'reason': 'hidden/disabled; no device state is fabricated to enable this field'})
                continue
            self.combo(window)
        # Only the isolated, disconnected power fixture is used here. Preserve
        # every channel selection while checking real native mouse/Space input.
        checkbox_ids = (20, 21, 22) if self.args.prefix.endswith('-power-monitor') else ()
        if '-power-settings-' in self.args.prefix:
            checkbox_ids += (201, 231, 232)
        for identifier in checkbox_ids:
            checkbox = self.find_control(root, identifier)
            if not checkbox or not self.user.IsWindowVisible(checkbox):
                continue
            if not self.user.IsWindowEnabled(checkbox):
                self.report['skipped_controls'].append({'id': identifier,
                    'reason': 'disabled without a connected power device; theme captured, input not fabricated'})
                continue
            before = self.query(checkbox, 0xf0)
            require(before in (0, 1), 'Power checkbox has unexpected initial state')
            self.click_window(checkbox)
            self.wait(lambda: self.focus_state()['focus'] == checkbox and
                      self.query(checkbox, 0xf0) == 1 - before,
                      'power checkbox mouse click toggles native state once')
            self.screenshot('checkbox-' + str(identifier) + '-clicked')
            self.key(0x20)
            self.wait(lambda: self.query(checkbox, 0xf0) == before,
                      'power checkbox Space restores original native state')
            self.check('power checkbox mouse and Space retain native state',
                       id=identifier, before=before, after_click=1 - before, restored=before)
        self.screenshot('controls-final')
        self.report['combo_count_examined'] = len(children)


    def settings_dialog(self):
        found = []
        @self.enum_callback
        def inspect(window, _):
            pid = w.DWORD()
            self.user.GetWindowThreadProcessId(window, c.byref(pid))
            name = c.create_unicode_buffer(64)
            self.user.GetClassNameW(window, name, len(name))
            if (pid.value == self.args.pid and self.user.IsWindowVisible(window)
                    and name.value == '#32770' and '设置' in self.caption(window)):
                found.append(window)
            return True
        self.user.EnumWindows(inspect, 0)
        require(len(found) <= 1, 'Multiple visible Settings dialogs for one application')
        return found[0] if found else 0

    def open_settings(self, keyboard=False):
        if keyboard:
            self.click_window(self.control(107))
            self.key(0x5d)  # VK_APPS must open Settings, never paste.
        else:
            self.click_window(self.control(303))
        self.wait(lambda: self.settings_dialog(), 'top Settings opens the actual native dialog')
        dialog = self.settings_dialog()
        self.args.root = dialog
        require(self.user.GetWindow(dialog, 4) == self.window, 'Settings owner must be the main window')
        require(not self.user.IsWindowEnabled(self.window), 'Modal Settings did not disable its owner')
        require(not (self.user.GetWindowLongPtrW(dialog, -20) & 8), 'Settings must not become globally topmost')
        self.wait(lambda: self.user.GetForegroundWindow() == dialog, 'Settings obtains initial focus')
        self.observe_dialog_presentation(dialog, 'settings-opened', (2501, 1, 2))
        return dialog

    def close_settings(self, dialog, accept=False):
        button = self.find_control(dialog, 1 if accept else 2)
        require(button, 'Missing Settings save/cancel footer action')
        self.click_window(button)
        self.wait(lambda: not self.user.IsWindow(dialog), 'Settings closes after footer action')
        self.wait(lambda: self.user.IsWindowEnabled(self.window), 'Settings owner is enabled again')
        self.wait(lambda: self.user.GetForegroundWindow() == self.window, 'owner regains foreground')
        require(not (self.user.GetWindowLongPtrW(self.window, -20) & 8), 'Owner became globally topmost')
        self.args.root = 0
        focus = self.focus_state()
        require(focus['focus'] == self.window or self.user.IsChild(self.window, focus['focus']),
                'Settings left focus on a destroyed window or outside its owner')
        self.check('Settings owner/foreground restored after ' + ('save' if accept else 'cancel'),
                   focus=focus)

    def popup_restoration(self):
        """Static client-body check; run with a fresh profile and no live output."""
        self.report['limitations'].append('Static client body only; excludes title, toolbar, live output and transient frames')
        desktop = self.desktop_rect()
        client = tuple(self.client_rect())
        left, top, right, bottom = client
        top += round(72 * self.scale)  # Modal focus and hover may legitimately change toolbar ink.
        require(desktop[0] <= left < right <= desktop[2] and desktop[1] <= top < bottom <= desktop[3],
                'The main client body must be entirely on screen')
        body = (left, top, right, bottom)
        window_top = self.rect(self.window)[1]
        title_point = ((left + right) // 2, (window_top + client[1]) // 2)

        def clear_hover():
            # Compare the same pointer state without masking or redrawing any client pixels.
            require(self.user.WindowFromPoint(POINT(*title_point)) == self.window,
                    'The main window title bar must be exposed')
            self.move_mouse(title_point)
            time.sleep(.25)

        def snapshot(label):
            require(tuple(self.client_rect()) == client and self.desktop_rect() == desktop,
                    'Client or desktop geometry changed during the popup test')
            self.capture(label)
            frame, raw = self.pending_pixels[-1]
            self.flush_frames()
            return frame, raw

        def compare(a, b, area):
            l, t, r, d = area
            if l >= r or t >= d:
                return 0
            width = desktop[2] - desktop[0]
            count = 0
            for y in range(t, d):
                first = ((y - desktop[1]) * width + l - desktop[0]) * 4
                end = first + (r - l) * 4
                row_a, row_b = a[first:end], b[first:end]
                if row_a != row_b:
                    count += sum(row_a[i:i + 3] != row_b[i:i + 3] for i in range(0, end - first, 4))
            return count

        def pixel(raw, x, y):
            width = desktop[2] - desktop[0]
            offset = ((y - desktop[1]) * width + x - desktop[0]) * 4
            return raw[offset:offset + 3]

        def observe(dialog, label):
            self.wait(lambda: self.user.GetForegroundWindow() == dialog, label + ' foreground')
            time.sleep(.15)
            return self.rect(dialog), *snapshot(label)

        def visible_control(dialog, identifier):
            hwnd = self.find_control(dialog, identifier)
            return bool(hwnd and self.user.IsWindowVisible(hwnd))

        notebook = self.control(112)
        notebook_buttons = tuple(self.find_control(notebook, identifier) for identifier in (414, 415))
        for name, opener, page, dismissal in (
                ('settings-cancel', 303, None, 'cancel'),
                ('settings-shortcuts', 303, 2531, 'close'),
                ('settings-mcp', 303, 2532, 'cancel'),
                ('settings-nested-diagnostics', 303, None, 'nested'),
                ('ssh', 100, None, 'cancel'), ('serial', 101, None, 'cancel'),
                ('remote-serial', 101, 1036, 'cancel'), ('telnet', 102, None, 'cancel'),
                ('command-import', 414, None, 'file-cancel'), ('command-export', 415, None, 'file-cancel'),
                ('settings-save', 303, None, 'save')):
            require(self.user.GetForegroundWindow() == self.window, 'Main window lost foreground')
            clear_hover()
            before, pixels = snapshot(name + '-before')
            time.sleep(.3)
            _, stable = snapshot(name + '-baseline-stability')
            require(compare(pixels, stable, body) == 0, 'Client body is not static before ' + name)
            status = status_bounds = None
            if dismissal == 'save':
                status = self.control(111)  # MainWindow::IdStatus (STATIC).
                require(self.user.IsWindowVisible(status), 'Settings save requires a visible status control')
                status_bounds = self.rect(status)
            action = self.find_control(notebook, opener) if dismissal == 'file-cancel' else self.control(opener)
            require(action, 'Missing popup opener for ' + name)
            focus_before = self.focus_state()['focus']
            button_bounds = {button: self.rect(button) for button in notebook_buttons if button}
            self.click_window(action)
            self.wait(lambda: self.owned_dialog(self.window), name + ' opens an owned popup')
            dialog = self.owned_dialog(self.window)
            self.args.root = dialog
            require(not self.user.IsWindowEnabled(self.window), name + ' did not disable its modal owner')
            observations = [observe(dialog, name + '-opened')]
            if page == 1036:
                self.select_combo(self.find_control(dialog, page), 1)
                self.wait(lambda: visible_control(dialog, 1014), 'Remote Serial shows the host field')
                observations.append(observe(dialog, name + '-remote'))
            elif page:
                self.click_window(self.find_control(dialog, page))
                anchor = 2521 if page == 2531 else 1501  # Shortcut mode / MCP enable.
                self.wait(lambda: visible_control(dialog, anchor) and not visible_control(dialog, 2501),
                          name + ' shows the selected page and hides the General controls')
                observations.append(observe(dialog, name + '-switched'))
            if dismissal == 'nested':
                self.click_window(self.find_control(dialog, 2206))
                self.wait(lambda: self.owned_dialog(dialog), 'nested diagnostics file dialog')
                nested = self.owned_dialog(dialog)
                self.args.root = nested
                observations.append(observe(nested, name + '-file-dialog'))
                self.key(0x1b)
                self.wait(lambda: not self.user.IsWindow(nested), 'nested dialog cancels')
                self.wait(lambda: self.user.GetForegroundWindow() == dialog, 'Settings regains focus')
                self.args.root = dialog
            if dismissal == 'close':
                self.chord(0x12, 0x73)  # Alt+F4 exercises the system close path (WM_CLOSE).
            else:
                self.click_window(self.find_control(dialog, 1 if dismissal == 'save' else 2))
            self.wait(lambda: not self.user.IsWindow(dialog), name + ' closes')
            self.wait(lambda: self.user.GetForegroundWindow() == self.window and self.user.IsWindowEnabled(self.window),
                      name + ' restores its owner')
            self.args.root = 0
            pending = [identifier for identifier in (106, 107, 111, 112)
                       if (child := self.find_control(self.window, identifier)) and
                       self.user.GetUpdateRect(child, None, False)]
            clear_hover()
            if status:
                self.wait(lambda: '终端设置已保存' in self.native_control_text(status),
                          'Settings save reports completion in the main status control', timeout=2)
            after, restored = snapshot(name + '-restored')
            cover = []
            for bounds, frame, overlay in observations:
                intersection = (max(bounds[0], left), max(bounds[1], top),
                                min(bounds[2], right), min(bounds[3], bottom))
                cover.append({'bounds': bounds, 'frame': frame['path'],
                              'changed_body_pixels': compare(pixels, overlay, intersection)})
            expected_changes = []
            if status:
                require(self.control(111) == status and self.user.IsWindowVisible(status) and
                        self.rect(status) == status_bounds, 'Status control moved during Settings save')
                sl, st, sr, sb = status_bounds
                require(left <= sl < sr <= right and top <= st < sb <= bottom,
                        'Status control is outside the static client body')
                expected_changes.append(status_bounds)
            focus_after = self.focus_state()['focus']
            if focus_before != focus_after:
                # The notebook draws a small neutral underline for a focused
                # import/export button. Confirm that ink at the same HWND's
                # exact cue location before excluding only its occupied area.
                for button, focused in ((focus_before, pixels), (focus_after, restored)):
                    if button not in button_bounds:
                        continue
                    require(self.rect(button) == button_bounds[button], 'Notebook button moved during popup')
                    bl, _, br, bb = button_bounds[button]
                    cx = (bl + br) // 2
                    half = (6 * self.dpi + 48) // 96
                    height = max(1, (2 * self.dpi + 48) // 96)
                    y = bb - (2 * self.dpi + 48) // 96
                    cue = (cx - half, y - height, cx + half, y)
                    require(left <= cue[0] < cue[2] <= right and top <= cue[1] < cue[3] <= bottom,
                            'Notebook focus cue is outside the static client body')
                    ink = pixel(focused, cx, y - (height + 1) // 2)
                    if ink in (bytes((115, 110, 110)), bytes((157, 152, 152))):  # BGR focus colors.
                        expected_changes.append(cue)
            delta = compare(pixels, restored, body) - sum(compare(pixels, restored, area) for area in expected_changes)
            self.report.setdefault('popup_restoration', []).append({
                'case': name, 'body': body, 'before': before['path'], 'after': after['path'],
                'popups': cover, 'pending_child_ids_after_close': pending,
                'expected_change_bounds': expected_changes,
                'focus_before': focus_before, 'focus_after': focus_after,
                'expected_status_change_bounds': status_bounds, 'unrestored_body_pixels': delta})
            require(any(item['changed_body_pixels'] for item in cover), name + ' never visibly covered the client body')
            require(delta == 0, f'{name} left {delta} changed pixels in the static client body')
            self.check(name + ' restores static client pixels inside and outside popup bounds')

    def settings_state(self, dialog):
        result = {}
        for identifier in (2501, 2502, 2503, 2504, 2505, 2003, 2004, 2005, 2006, 2007, 2206):
            control = self.find_control(dialog, identifier)
            require(control and self.user.IsWindowVisible(control),
                    'Settings lost an existing terminal capability: ' + str(identifier))
            result[str(identifier)] = {'enabled': bool(self.user.IsWindowEnabled(control)),
                                      'caption': self.caption(control)}
            if identifier <= 2503 and identifier >= 2501:
                result[str(identifier)]['value'] = self.query(control, 0xf0)  # BM_GETCHECK
            elif identifier in (2504, 2505):
                result[str(identifier)]['value'] = self.query(control, 0x147)
                result[str(identifier)]['count'] = self.query(control, 0x146)
        return result

    def select_combo(self, window, target):
        require(0 <= target < self.query(window, 0x146), 'Requested real combo option is absent')
        self.reveal_power_control(window)
        bounds = self.rect(window)
        self.click_window(window, (bounds[2] - max(8, round(16 * self.scale)),
                                   (bounds[1] + bounds[3]) // 2))
        self.wait(lambda: self.query(window, 0x157) != 0, 'Actual dropdown opens for requested selection')
        self.key(0x24)
        for _ in range(target):
            self.key(0x28)
        self.key(0x0d)
        self.wait(lambda: self.query(window, 0x157) == 0 and self.query(window, 0x147) == target,
                  'Actual dropdown commits the requested keyboard selection')

    def set_settings(self, dialog, values):
        for identifier, value in values.items():
            control = self.find_control(dialog, identifier)
            current = self.query(control, 0xf0 if identifier <= 2503 else 0x147)
            if current != value:
                if identifier <= 2503:
                    self.click_window(control)
                    self.wait(lambda: self.query(control, 0xf0) == value, 'Settings checkbox changed')
                else:
                    self.select_combo(control, value)

    @staticmethod
    def setting_values(state, identifiers):
        return {identifier: state[str(identifier)]['value'] for identifier in identifiers}

    def settings_drafts(self, session):
        dialog = self.open_settings()
        before = self.settings_state(dialog)
        self.report['settings_initial_state'] = before
        checkbox = self.find_control(dialog, 2501)
        initial_check = self.query(checkbox, 0xf0)
        self.click_window(checkbox)
        self.wait(lambda: self.focus_state()['focus'] == checkbox and
                  self.query(checkbox, 0xf0) == 1 - initial_check,
                  'actual checkbox click focuses and toggles native state once')
        self.screenshot('settings-checkbox-mouse-focused')
        self.key(0x20)
        self.wait(lambda: self.query(checkbox, 0xf0) == initial_check,
                  'Space toggles the focused native checkbox once')
        self.screenshot('settings-checkbox-space-toggled')
        self.key(0x20)
        self.wait(lambda: self.query(checkbox, 0xf0) == 1 - initial_check,
                  'second Space restores the clicked checkbox state')
        # Restore the pre-test draft via another real key before save/cancel checks.
        self.key(0x20)
        self.wait(lambda: self.query(checkbox, 0xf0) == initial_check,
                  'third Space restores the original Settings draft')
        self.check('native checkbox mouse focus and Space toggle retain keyboard semantics',
                   id=2501, initial=initial_check, clicked=1 - initial_check,
                   after_space=initial_check, after_second_space=1 - initial_check,
                   restored=self.query(checkbox, 0xf0), focus=self.focus_state())
        # CMD submits complete lines with CRLF; its Enter control is deliberately
        # disabled. Do not turn a fixed protocol rule into a fake configurable test.
        identifiers = (2501, 2502, 2503, 2504) if session else (2501, 2502)
        original = self.setting_values(before, identifiers)
        changed = {identifier: (1 - value if identifier <= 2503 else
                               (value + 1) % before[str(identifier)]['count'])
                   for identifier, value in original.items()}
        self.set_settings(dialog, changed)
        self.close_settings(dialog)
        dialog = self.open_settings()
        require(self.setting_values(self.settings_state(dialog), identifiers) == original,
                'Cancel committed Settings draft changes')
        self.check('Settings Cancel discards draft changes', values=original)
        self.set_settings(dialog, changed)
        self.close_settings(dialog, accept=True)
        dialog = self.open_settings()
        require(self.setting_values(self.settings_state(dialog), identifiers) == changed,
                'Save did not commit Settings draft changes')
        self.check('Settings Save commits draft changes', values=changed)
        self.set_settings(dialog, original)
        self.close_settings(dialog, accept=True)
        return original

    def no_session(self):
        dialog = self.open_settings()
        state = self.settings_state(dialog)
        for identifier in (2503, 2504, 2505, 2003, 2004, 2005, 2006, 2007):
            require(not state[str(identifier)]['enabled'],
                    'Settings exposes a session action without a session: ' + str(identifier))
        for identifier in (2501, 2502, 2206):
            require(state[str(identifier)]['enabled'], 'Global/instance Settings action is unavailable')
        self.check('no-session Settings disables session actions and keeps global actions', controls=state)
        self.close_settings(dialog)
        self.settings_drafts(False)

    def owned_dialog(self, owner):
        found = []
        @self.enum_callback
        def inspect(window, _):
            pid = w.DWORD()
            self.user.GetWindowThreadProcessId(window, c.byref(pid))
            if (pid.value == self.args.pid and self.user.IsWindowVisible(window)
                    and self.user.GetWindow(window, 4) == owner):
                found.append(window)
            return True
        self.user.EnumWindows(inspect, 0)
        require(len(found) <= 1, 'Multiple visible modal children of Settings')
        return found[0] if found else 0

    def save_from_settings(self, settings, identifier, name, expected=None, before_accept=None):
        self.click_window(self.find_control(settings, identifier))
        self.wait(lambda: self.owned_dialog(settings), 'Settings opens a native Save As dialog')
        dialog = self.owned_dialog(settings)
        self.wait(lambda: self.user.GetForegroundWindow() == dialog, 'Save As receives foreground')
        require(not self.user.IsWindowEnabled(settings) and not self.user.IsWindowEnabled(self.window),
                'Nested Save As did not disable both owner levels')
        require(not (self.user.GetWindowLongPtrW(dialog, -20) & 8), 'Save As became globally topmost')
        self.args.root = dialog
        self.screenshot(name + '-save-dialog')
        # Explorer's Save As HWND is visible before its filename edit exists.
        # Retain that early screenshot, then wait for the actual populated field.
        # Known edt1/cmb13 IDs are useful evidence, but are not assumed across
        # Windows versions. Match the unique prefilled export filename, allowing
        # the shell's hidden extension, rather than guessing the first Edit or
        # using a locale-dependent Alt+N accelerator.
        started = time.perf_counter()
        resolution = {'dialog': int(dialog), 'name': name, 'samples': []}
        self.report['save_dialog_controls'].append(resolution)
        default_name = (r'SerialCtl-network-diagnostics(?:\.json)?' if identifier == 2206 else
                        r'(?:\d{8}-\d{6}(?:-\d{1,3})?|SerialCtl-会话日志)(?:\.log)?')
        filename = 0

        def describe(window):
            class_name = c.create_unicode_buffer(128)
            self.user.GetClassNameW(window, class_name, len(class_name))
            return {'hwnd': int(window), 'class': class_name.value,
                    'id': self.user.GetDlgCtrlID(window),
                    'text': (self.native_control_text(window) if class_name.value.lower() == 'edit'
                             else self.caption(window)),
                    'visible': bool(self.user.IsWindowVisible(window)),
                    'enabled': bool(self.user.IsWindowEnabled(window)),
                    'bounds': self.rect(window)}

        def locate_filename():
            nonlocal filename
            edits = []
            @self.enum_callback
            def inspect(window, _):
                details = describe(window)
                if details['class'].lower() == 'edit':
                    details['ancestors'] = []
                    parent = self.user.GetParent(window)
                    for _ in range(8):
                        if not parent:
                            break
                        details['ancestors'].append(describe(parent))
                        if parent == dialog:
                            break
                        parent = self.user.GetParent(parent)
                    edits.append(details)
                return True
            self.user.EnumChildWindows(dialog, inspect, 0)
            if not resolution['samples'] or resolution['samples'][-1]['edits'] != edits:
                resolution['samples'].append({'elapsed_ms': round((time.perf_counter() - started) * 1000, 3),
                                              'edits': edits})
            matches = [edit for edit in edits if edit['visible'] and edit['enabled'] and
                       re.fullmatch(default_name, edit['text'], flags=re.IGNORECASE)]
            if len(matches) != 1:
                return False
            filename = matches[0]['hwnd']
            resolution.update(selected=matches[0], matched_by='unique prefilled export filename')
            return True

        self.wait(locate_filename, 'unique usable native Save As filename edit; see saved Edit/ancestor inventory', 15)
        self.screenshot(name + '-save-dialog-ready')
        path = self.output.resolve() / (self.args.prefix + '-' + name)
        require(not path.exists(), 'Refusing to overwrite a previous Settings evidence file: ' + str(path))
        self.click_window(filename)
        self.wait(lambda: self.focus_state()['focus'] == filename, 'actual click focuses native filename edit')
        self.chord(0x11, 0x41)  # Ctrl+A in the filename edit, never in terminal.
        self.text(str(path))
        self.wait(lambda: self.native_control_text(filename) == str(path),
                  'native filename edit contains actual typed export path')
        self.screenshot(name + '-save-dialog-typed')
        if before_accept is not None:
            before_accept(path)
        self.key(0x0d)
        self.wait(lambda: not self.user.IsWindow(dialog), 'Native Save As closes after saving', 10)
        self.args.root = settings
        self.wait(lambda: self.user.IsWindowEnabled(settings) and
                  self.user.GetForegroundWindow() == settings, 'Settings regains nested-modal focus')
        self.wait(path.exists, 'Settings actually writes the requested file', 10)
        data = path.read_bytes()
        require(data, 'Settings created an empty evidence export')
        if expected is not None:
            require(expected in data, 'Saved log omits the observed real CMD output')
        if identifier == 2206:
            decoded = json.loads(data.decode('utf-8-sig'))
            require(decoded.get('protocol') == 'serialctl.v1' and isinstance(decoded.get('records'), list),
                    'Settings diagnostics export is not the live protocol diagnostic structure')
        self.report['files'].append({'path': str(path), 'bytes': len(data),
                                     'sha256': hashlib.sha256(data).hexdigest()})
        self.check('Settings saves actual ' + name + ' with nested owner/focus intact',
                   bytes=len(data), focus=self.focus_state())

    def settings_session(self):
        original = self.settings_drafts(True)
        dialog = self.open_settings()
        state = self.settings_state(dialog)
        require(state['2504']['count'] == 4 and state['2505']['count'] == 4,
                'CMD Settings lost an encoding or Enter option')
        require(not state['2505']['enabled'] and state['2505']['value'] == 2,
                'CMD must clearly show its fixed CRLF line-submission behavior')
        self.report['settings_capabilities'] = {
            'checkboxes': ['local echo', 'timestamp', 'raw bytes'],
            'encoding_options': ['UTF-8', 'GBK', 'GB2312', 'CMD actual code page'],
            'enter_options': ['CR', 'LF', 'CRLF', 'none'],
            'actions': ['save log', 'clear', 'copy', 'select all', 'paste', 'save diagnostics']}
        self.combo(self.find_control(dialog, 2504))
        self.close_settings(dialog)
        self.report['limitations'].append('CMD Enter is fixed CRLF; presence of four Enter options is inspected, '
                                          'but configurable CR/LF/CRLF/none transmission needs a non-CMD session.')
        # Commit and re-open every encoding option, then restore the caller's state.
        for option in range(4):
            dialog = self.open_settings()
            self.set_settings(dialog, {2504: option})
            self.close_settings(dialog, accept=True)
            dialog = self.open_settings()
            actual = self.setting_values(self.settings_state(dialog), (2504,))
            require(actual == {2504: option}, 'Saved encoding option was not retained')
            self.check('Settings encoding option remains selected after Save', option=option)
            self.close_settings(dialog)
        dialog = self.open_settings()
        self.set_settings(dialog, original)
        self.close_settings(dialog, accept=True)
        token = 'SETTINGS_REAL_' + uuid.uuid4().hex[:10]
        result_file = self.output.resolve() / (self.args.prefix + '-' + token + '.txt')
        self.set_clipboard('echo ' + token + '>>"' + str(result_file) + '"\r\n'
                           'type "' + str(result_file) + '"\r\n')
        dialog = self.open_settings(keyboard=True)
        time.sleep(.2)
        require(not result_file.exists(), 'Keyboard context-menu key pasted terminal input')
        self.check('keyboard context key opens Settings without pasting')
        self.click_window(self.find_control(dialog, 2007))
        # cmd /Q can place stdout directly after its visible '>' prompt.
        # The exact result file below proves execution and prevents an echoed
        # input token from passing this check by itself.
        self.stdout_until((token + '\r\n').encode('ascii'))
        expected = token.encode('ascii') + b'\r\n'
        self.wait(lambda: result_file.exists() and result_file.read_bytes() == expected,
                  'Settings Paste executes the actual command once')
        time.sleep(.2)
        require(result_file.read_bytes() == expected, 'Settings Paste unexpectedly duplicated the command')
        self.report['files'].append({'path': str(result_file), 'bytes': len(expected),
                                     'sha256': hashlib.sha256(expected).hexdigest()})
        require(self.user.IsWindow(dialog), 'Immediate Settings paste unexpectedly closed the dialog')
        self.check('Settings Paste executes real CMD stdout while remaining open', marker=token)
        self.click_window(self.find_control(dialog, 2006))
        self.wait(lambda: self.user.IsWindowEnabled(self.find_control(dialog, 2005)),
                  'Select All enables Copy')
        self.set_clipboard('SETTINGS_COPY_SENTINEL')
        self.click_window(self.find_control(dialog, 2005))
        self.wait(lambda: token in (self.clipboard() or ''), 'Settings Copy contains actual terminal output')
        self.check('Settings Select All / Copy reads real terminal text', marker=token)
        self.save_from_settings(dialog, 2003, 'settings-session.log', token.encode('ascii'))
        self.save_from_settings(dialog, 2206, 'settings-network.json')
        self.click_window(self.find_control(dialog, 2004))
        self.wait(lambda: not self.user.IsWindowEnabled(self.find_control(dialog, 2005)),
                  'Clear removes the active terminal selection')
        self.check('Settings Clear removes active selection')
        self.close_settings(dialog)

    def right_click(self, point):
        require(self.user.WindowFromPoint(POINT(*point)) == self.control(107),
                'Right-click paste point is not inside the real terminal')
        self.move_mouse(point)
        self.user.mouse_event(8, 0, 0, 0, 0)
        self.trace.append({**self.timestamp(), 'event': 'right_down'})
        time.sleep(.025)
        self.user.mouse_event(16, 0, 0, 0, 0)
        self.trace.append({**self.timestamp(), 'event': 'right_up'})
        time.sleep(.08)
        require(not self.user.FindWindowW('#32768', None), 'Terminal right click still opens an old menu')

    def select_range(self, start, end, expected, label):
        self.set_clipboard('SERIALCTL_SELECTION_SENTINEL')
        time.sleep(self.user.GetDoubleClickTime() / 1000 + .02)
        self.move_mouse(start)
        require(self.user.WindowFromPoint(POINT(*start)) == self.control(107),
                'Selection start does not hit the real terminal')
        self.button(True)
        time.sleep(.04)
        for step in range(1, 9):
            self.move_mouse((round(start[0] + (end[0] - start[0]) * step / 8),
                             round(start[1] + (end[1] - start[1]) * step / 8)))
            time.sleep(.015)
        # Copy only on selection completion, not continuously on mouse moves.
        require(self.clipboard() == 'SERIALCTL_SELECTION_SENTINEL',
                'Dragging overwrote clipboard before selection was completed')
        self.button(False)
        self.assert_clipboard(expected, label)
        self.screenshot(label)

    def stdout_until(self, marker, timeout=15):
        deadline = time.monotonic() + timeout
        while marker not in self.raw:
            remaining = deadline - time.monotonic()
            require(remaining > 0, 'Missing real CMD stdout: ' + repr(marker))
            try:
                event = self.client.next_event(self.resource, timeout=remaining)
            except queue.Empty as error:
                raise AssertionError('Missing real CMD stdout: ' + repr(marker)) from error
            self.report['websocket_events'].append(event)
            if event.get('kind') == 'output':
                self.raw.extend(base64.b64decode(event['data'], validate=True))

    def terminal(self):
        require(self.args.native_dir is not None, '--native-dir is required for terminal observations')
        sys.path.insert(0, str(self.args.native_dir.resolve()))
        from serialctl_ws import Client
        terminal = self.control(107)
        self.click_window(terminal)
        self.wait(lambda: self.focus_state()['focus'] == terminal, 'terminal acquires actual focus')
        with Client('127.0.0.1') as self.client:
            resources = self.client.resources()['resources']
            sessions = [item for item in resources if item['kind'] == 'cmd' and item['connected']]
            require(sessions, 'Caller must provide an idle real CMD with an empty draft')
            self.resource = sessions[-1]['id']
            self.report['observed_resource'] = self.resource
            self.client.subscribe(self.resource, self.client.events_since(self.resource, 0)['cursor'])
            self.command('chcp 65001')
            self.wait(lambda: self.client.request('session.get', self.resource)['inputCodePage'] == 65001,
                      'real CMD changes to UTF-8', 10)
            # A one-cell prompt prevents a runner-specific long working
            # directory from scrolling the known selection fixture off-screen.
            self.command('prompt $G')
            self.report['fixture_prompt'] = 'prompt $G (isolated CMD test session)'
            # New shared Settings must be available with an active terminal.
            self.settings_session()
            self.click_window(terminal)
            self.wait(lambda: self.focus_state()['focus'] == terminal, 'focus returns to terminal')
            metrics = {}
            for key in ('CellWidth', 'LineHeight', 'TextLeft', 'TextTop', 'VisibleColumns', 'VisibleRows'):
                value = int(self.user.GetPropW(terminal, 'SerialCtl.' + key) or 0)
                require(value > 0, 'Missing read-only measured terminal geometry: ' + key)
                metrics[key] = value
            self.report['terminal_geometry'] = metrics
            require(metrics['VisibleRows'] >= 8, 'Need at least eight visible terminal rows for fixture')
            require(metrics['VisibleColumns'] >= 24, 'Need at least 24 visible terminal columns for fixture')
            # The two real spaces end the first visual row. A copy path that
            # trims each wrapped row loses these spaces and must fail here.
            long_line = ('SOFT_' + 'q' * (metrics['VisibleColumns'] - 7) +
                         '  ' + 'AFTER_WRAP  TRAILING ')
            line0, line1 = '复制中文 COPYWORD  ', 'HARD_LINE'
            token = uuid.uuid4().hex[:10]
            ready = 'MOUSE_READY_' + token
            payload = '\x1b[3J\x1b[H' + line0 + '\r\n' + line1 + '\r\n' + long_line + '\r\n' + ready + '\r\n'
            script = "[Console]::OutputEncoding=New-Object Text.UTF8Encoding($false);[Console]::Write('" + payload + "')"
            encoded = base64.b64encode(script.encode('utf-16-le')).decode('ascii')
            self.command('powershell -NoProfile -EncodedCommand ' + encoded)
            self.stdout_until(ready.encode())
            time.sleep(.2)
            self.screenshot('selection-fixture-output')
            bounds = self.rect(terminal)
            def cell(column, row):
                return (bounds[0] + metrics['TextLeft'] + column * metrics['CellWidth'] + metrics['CellWidth'] // 2,
                        bounds[1] + metrics['TextTop'] + row * metrics['LineHeight'] + metrics['LineHeight'] // 2)
            self.select_range(cell(0, 0), cell(7, 0), '复制中文', 'drag-chinese-auto-copy')
            self.select_range(cell(0, 0), cell(len(line1) - 1, 1), line0 + '\r\n' + line1,
                              'drag-hard-break-auto-copy')
            end_column = (len(long_line) - 1) % metrics['VisibleColumns']
            end_row = 2 + (len(long_line) - 1) // metrics['VisibleColumns']
            self.select_range(cell(0, 2), cell(end_column, end_row), long_line,
                              'drag-soft-wrap-preserves-written-spaces')
            self.set_clipboard('SERIALCTL_DOUBLE_CLICK_SENTINEL')
            time.sleep(self.user.GetDoubleClickTime() / 1000 + .02)
            point = cell(11, 0)
            self.click(point)
            time.sleep(.06)
            self.click(point)
            self.assert_clipboard('COPYWORD', 'double-click-word-auto-copy')
            self.screenshot('double-click-word-selected')
            time.sleep(self.user.GetDoubleClickTime() / 1000 + .02)
            self.click(cell(0, 6))
            require(self.clipboard() == 'COPYWORD', 'Ordinary non-selection click overwrote clipboard')
            self.check('ordinary click preserves clipboard')
            fixture = Path(os.environ['TEMP']) / ('SerialCtl-mouse-' + token)
            fixture.mkdir()
            once = fixture / 'once.txt'
            marker = 'RIGHT_PASTE_' + token
            self.set_clipboard('echo ' + marker + '>>"' + str(once) + '"\r\n')
            self.right_click(cell(1, 6))
            expected = marker.encode('ascii') + b'\r\n'
            self.wait(lambda: once.exists() and once.read_bytes() == expected,
                      'one right-click executes one command and writes exact file bytes', 10)
            time.sleep(.35)
            require(once.read_bytes() == expected, 'One right-click duplicated the submitted command')
            self.report['files'].append({'path': str(once), 'base64': base64.b64encode(once.read_bytes()).decode(),
                                         'sha256': hashlib.sha256(once.read_bytes()).hexdigest()})
            self.command('type "' + str(once) + '"')
            self.stdout_until(expected)
            self.check('one right-click produces exactly one real command result', expected_bytes=expected.hex())
            tail = fixture / 'tail.txt'
            tail_marker = 'DEFERRED_TAIL_' + token
            self.set_clipboard('echo ' + tail_marker + '>"' + str(tail) + '"')
            self.right_click(cell(1, 6))
            time.sleep(.25)
            require(not tail.exists(), 'Right-click appended an unrequested Enter to an incomplete command')
            self.key(0x0d)
            tail_expected = tail_marker.encode('ascii') + b'\r\n'
            self.wait(lambda: tail.exists() and tail.read_bytes() == tail_expected,
                      'explicit Enter executes pending paste draft', 10)
            self.check('right-click without newline stays a draft until Enter')
            self.report['files'].append({'path': str(tail), 'base64': base64.b64encode(tail.read_bytes()).decode(),
                                         'sha256': hashlib.sha256(tail.read_bytes()).hexdigest()})
            # Reject the complete pasted batch before any prefix executes when
            # its final draft exceeds the CMD limit. Preserve the original draft.
            preserved = fixture / 'preserved.txt'
            rejected = fixture / 'must-not-execute.txt'
            draft_marker = 'PRESERVED_DRAFT_' + token
            draft = 'echo ' + draft_marker + '>"' + str(preserved) + '"'
            self.text(draft)
            draft_length = lambda: int(self.user.GetPropW(terminal, 'SerialCtl.CmdDraftLength') or 0) - 1
            self.wait(lambda: draft_length() == len(draft), 'read-only geometry reports original CMD draft')
            self.set_clipboard('\r\necho REJECTED>"' + str(rejected) + '"\r\n' + 'q' * 8192)
            self.right_click(cell(1, 6))
            time.sleep(.25)
            require(not preserved.exists() and not rejected.exists(),
                    'Oversized multiline paste executed its prefix before rejecting the tail')
            require(draft_length() == len(draft), 'Rejected multiline paste changed the original draft')
            self.key(0x0d)
            draft_expected = draft_marker.encode('ascii') + b'\r\n'
            self.wait(lambda: preserved.exists() and preserved.read_bytes() == draft_expected,
                      'original draft remains exactly executable after oversized-paste rejection', 10)
            require(not rejected.exists(), 'Rejected multiline command ran after the later explicit Enter')
            self.check('oversized multiline paste rejects before any command and preserves original draft',
                       rejected_tail_characters=8192, original_draft_characters=len(draft),
                       actual_result_base64=base64.b64encode(draft_expected).decode())
            self.report['files'].append({'path': str(preserved), 'base64': base64.b64encode(draft_expected).decode(),
                                         'sha256': hashlib.sha256(draft_expected).hexdigest()})
            self.screenshot('right-paste-executed')
            self.report['observed_output_base64'] = base64.b64encode(self.raw).decode()
            self.report['state_after'] = self.client.request('session.get', self.resource)


def arguments():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--window', required=True, type=lambda value: int(value, 0))
    parser.add_argument('--pid', required=True, type=int)
    parser.add_argument('--output', required=True)
    parser.add_argument('--prefix', required=True)
    parser.add_argument('--mode', required=True, choices=('controls', 'select-combo', 'terminal', 'no-session', 'popup-restoration'))
    parser.add_argument('--root', type=lambda value: int(value, 0), default=0)
    parser.add_argument('--native-dir', type=Path)
    parser.add_argument('--control-id', type=int)
    parser.add_argument('--selection', type=int)
    return parser.parse_args()


def main():
    args = arguments()
    if os.name != 'nt':
        raise SystemExit('This test requires a real Windows interactive desktop; Linux cannot pass it')
    test = GlobalActions(args)
    code = 1
    try:
        if args.mode == 'controls':
            test.controls()
        elif args.mode == 'select-combo':
            test.select_control_option()
        elif args.mode == 'terminal':
            test.terminal()
        elif args.mode == 'popup-restoration':
            test.popup_restoration()
        else:
            test.no_session()
        test.report['status'] = 'PASS'
        code = 0
    except Exception as error:
        test.report.update(status='FAIL', error=str(error), traceback=traceback.format_exc())
        print(test.report['traceback'], file=sys.stderr)
        with contextlib.suppress(Exception):
            test.button(False)
            test.screenshot('failure')
    finally:
        test.report['completed_utc'] = datetime.datetime.now(datetime.timezone.utc).isoformat()
        test.report['exit_code'] = code
        test.save()
    print(test.report['status'] + ': ' + args.prefix + ' ' + args.mode)
    return code


if __name__ == '__main__':
    raise SystemExit(main())
