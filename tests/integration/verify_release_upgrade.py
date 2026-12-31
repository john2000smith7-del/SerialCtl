"""Run original-identity Windows clients against an exact signed candidate.

Only an isolated GitHub-hosted Windows account is supported. The public JSON
and immutable ZIP are inputs. This program never receives a signing key.
"""
import argparse
import ctypes as c
from ctypes import wintypes as w
import hashlib
from http.server import SimpleHTTPRequestHandler, ThreadingHTTPServer
from itertools import islice
import json
import os
from pathlib import Path
import shutil
import subprocess
import threading
import time
import uuid
import zipfile
import re


MAIN_WINDOW_CLASS = 'SerialCtlWin7NativeWindowV3'
UPDATE_RESTART_ID = 325
STATUS_ID = 111
CONNECTION_LIST_ID = 106
CMD_ID = 300
# This fixture starts exactly one CMD session, so the batch action on
# newer clients disconnects only that session, without closing its card.
# Legacy clients also have a batch button (302); prefer their dedicated
# per-card control when it exists. It can be hidden until a session opens.
# New clients expose only the batch action.
DISCONNECT_CONTROLS = (
    (105, '断开连接', '关闭卡片'),
    (302, '断开所有连接（不含 AI 和测试）', '关闭已断开的卡片（不含 AI 和测试）'),
)


def update_action(window, get_child, class_name, text, *, expects_capsule=False):
    # The control is created before the main window is shown, even if hidden.
    action = get_child(window, UPDATE_RESTART_ID)
    if action:
        require(class_name(action).upper() == 'BUTTON' and text(action) == 'Update Restart',
                'Unexpected control at Update Restart ID')
    else:
        require(not expects_capsule, 'Expected Update Restart control is missing from the initial main window')
    return action


def disconnect_action(window, get_child, class_name):
    for control_id, connected, disconnected in DISCONNECT_CONTROLS:
        action = get_child(window, control_id)
        if action:
            require(class_name(action).upper() == 'BUTTON',
                    f'Unexpected control at disconnect ID {control_id}')
            return action, connected, disconnected
    raise RuntimeError('No supported disconnect control in the capsule client')


def validate_client_versions(previous, older, candidate, *, forward_fixture):
    version_key = lambda value: tuple(map(int, value[1:].split('.')))
    require(version_key(previous) < version_key(candidate) and
            ((older is None and not forward_fixture) or
             (older is not None and (version_key(older) < version_key(previous) or
                                     (forward_fixture and older == previous)))),
            'Require a newer target; only forward testing may compare same-version development and released clients')


def archive_version(path):
    with zipfile.ZipFile(path) as archive:
        lines = archive.read('VERSION').decode('utf-8-sig').splitlines()
    require(len(lines) == 2 and lines[0].startswith('PROJECT_VERSION='), 'Invalid client VERSION')
    version = lines[0].split('=', 1)[1]
    require(re.fullmatch(r'V(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)', version), 'Invalid client version')
    require(lines[1] == 'CPP_VERSION=' + version, 'Client version entries disagree')
    return version


def require(value,message):
    if not value:raise RuntimeError(message)

def main():
    p=argparse.ArgumentParser(description=__doc__)
    for arg in ('candidate','metadata','previous','output'):p.add_argument('--'+arg,type=Path,required=True)
    p.add_argument('--older',type=Path,help='Additional older released client when required by the release path')
    p.add_argument('--forward-fixture',action='store_true',
                   help='Isolated forward test: previous is the development build; allow the same version as the released build')
    p.add_argument('--previous-expects-capsule',action='store_true',
                   help='Require a capsule in the development client; detect the released client independently')
    args=p.parse_args()
    if args.previous_expects_capsule and not args.forward_fixture:
        p.error('--previous-expects-capsule requires --forward-fixture')
    require(os.name=='nt' and os.environ.get('RUNNER_ENVIRONMENT')=='github-hosted','Requires isolated hosted Windows')
    args.output.mkdir(parents=True,exist_ok=False)
    user=c.WinDLL('user32',use_last_error=True);shell=c.WinDLL('shell32')
    kernel=c.WinDLL('kernel32',use_last_error=True)
    kernel.CreateFileW.argtypes=(w.LPCWSTR,w.DWORD,w.DWORD,c.c_void_p,w.DWORD,w.DWORD,w.HANDLE)
    kernel.CreateFileW.restype=w.HANDLE
    kernel.ReadFile.argtypes=(w.HANDLE,c.c_void_p,w.DWORD,c.POINTER(w.DWORD),c.c_void_p)
    kernel.CloseHandle.argtypes=(w.HANDLE,)
    callback=c.WINFUNCTYPE(w.BOOL,w.HWND,w.LPARAM)
    user.EnumWindows.argtypes=(callback,w.LPARAM)
    user.GetWindowThreadProcessId.argtypes=(w.HWND,c.POINTER(w.DWORD))
    user.GetClassNameW.argtypes=(w.HWND,w.LPWSTR,c.c_int)
    user.GetWindowTextW.argtypes=(w.HWND,w.LPWSTR,c.c_int)
    user.IsWindowVisible.argtypes=(w.HWND,)
    user.IsWindowEnabled.argtypes=(w.HWND,)
    user.SendMessageW.argtypes=(w.HWND,w.UINT,c.c_size_t,c.c_ssize_t);user.SendMessageW.restype=c.c_ssize_t
    user.GetDlgItem.argtypes,user.GetDlgItem.restype=(w.HWND,c.c_int),w.HWND
    user.GetWindowRect.argtypes=(w.HWND,c.c_void_p)
    user.PostMessageW.argtypes=(w.HWND,w.UINT,c.c_size_t,c.c_ssize_t)
    user.SetForegroundWindow.argtypes=(w.HWND,)
    user.GetAncestor.argtypes,user.GetAncestor.restype=(w.HWND,w.UINT),w.HWND
    user.GetForegroundWindow.restype=w.HWND
    user.WindowFromPoint.argtypes,user.WindowFromPoint.restype=(w.POINT,),w.HWND
    user.SendMessageTimeoutW.argtypes=(w.HWND,w.UINT,c.c_size_t,c.c_ssize_t,w.UINT,w.UINT,c.POINTER(c.c_size_t))
    user.SendMessageTimeoutW.restype=c.c_ssize_t
    def class_name(h):
        name=c.create_unicode_buffer(128);user.GetClassNameW(h,name,len(name))
        return name.value
    def window_title(h):
        title=c.create_unicode_buffer(256);user.GetWindowTextW(h,title,len(title))
        return title.value
    def is_app_window(h):
        cls=class_name(h)
        if cls==MAIN_WINDOW_CLASS:return True
        return cls.startswith('Qt5') and 'QWindow' in cls and window_title(h)=='SerialCtl'
    def windows(cls=None):
        result=[]
        @callback
        def visit(h,_):
            if user.IsWindowVisible(h) and (cls is None or class_name(h)==cls):result.append(h)
            return True
        user.EnumWindows(visit,0);return result
    def app_windows():
        return [h for h in windows() if is_app_window(h)]
    require(not app_windows(),'An existing GUI instance is running')
    def wait(fn,seconds=60,*,message='Upgrade stage timed out'):
        deadline=time.monotonic()+seconds
        while time.monotonic()<deadline:
            value=fn()
            if value:return value
            time.sleep(.05)
        raise RuntimeError(message)
    def click(h, *, strict=False):
        require(h and user.IsWindowVisible(h) and user.IsWindowEnabled(h),'Missing or disabled click target')
        rect=(c.c_long*4)();require(user.GetWindowRect(h,c.byref(rect)),'Cannot find click target bounds')
        point=w.POINT((rect[0]+rect[2])//2,(rect[1]+rect[3])//2)
        if strict:
            root=user.GetAncestor(h,2);user.SetForegroundWindow(root)
            wait(lambda:user.GetForegroundWindow()==root,3)
            require(user.SetCursorPos(point.x,point.y) and user.WindowFromPoint(point)==h,'Click target is obscured')
        else:
            user.SetForegroundWindow(h);user.SetCursorPos(point.x,point.y)
        user.mouse_event(2,0,0,0,0);time.sleep(.025);user.mouse_event(4,0,0,0,0)
    def window_pid(h):
        pid=w.DWORD();user.GetWindowThreadProcessId(h,c.byref(pid));return pid.value
    def text(h, timeout=1500):
        # GetWindowTextW cannot retrieve another process's child-control text.
        buffer=c.create_unicode_buffer(512);result=c.c_size_t()
        require(user.SendMessageTimeoutW(h,0x0d,len(buffer),c.addressof(buffer),3,timeout,c.byref(result)),
                'Cannot read child text from a responsive window')
        return buffer.value
    def status_text(window):
        status=user.GetDlgItem(window,STATUS_ID)
        if status:
            try:return text(status,50)
            except RuntimeError:pass
        return None
    def log_bytes(path, limit=65537):
        # Observe only fixture installer logs, allowing append and stage cleanup.
        handle=kernel.CreateFileW(str(path),0x80000000,7,None,3,0x80,None)
        if handle==c.c_void_p(-1).value:raise c.WinError(c.get_last_error())
        try:
            buffer=c.create_string_buffer(limit);size=w.DWORD()
            if not kernel.ReadFile(handle,buffer,limit,c.byref(size),None):raise c.WinError(c.get_last_error())
            return buffer[:size.value]
        finally:
            kernel.CloseHandle(handle)
    def failure_snapshot(case_process, root, stage):
        snapshot={}
        def sample(key, fn):
            try:snapshot[key]=fn()
            except Exception as exc:snapshot[key+'Error']=type(exc).__name__
        if case_process is not None:
            pid=case_process.pid
            snapshot['oldPid']=pid
            sample('oldExitCode',case_process.poll)
            if 'oldExitCode' in snapshot:snapshot['oldAlive']=snapshot['oldExitCode'] is None
            def main_state():
                mains=[h for h in windows(MAIN_WINDOW_CLASS) if window_pid(h)==pid]
                snapshot['mainWindowVisible']=bool(mains)
                snapshot['capsuleVisible']=any(user.IsWindowVisible(user.GetDlgItem(h,UPDATE_RESTART_ID)) for h in mains)
                sample('statusText',lambda:status_text(mains[0]) if mains else None)
            def modal_titles():
                titles=[]
                for h in islice((h for h in windows('#32770') if window_pid(h)==pid),8):
                    title=c.create_unicode_buffer(256);user.GetWindowTextW(h,title,len(title))
                    titles.append(title.value)
                return titles
            try:main_state()
            except Exception as exc:snapshot['mainWindowError']=type(exc).__name__
            sample('modalTitles',modal_titles)
        def log_excerpt(path):
            try:
                contents=log_bytes(path,4097)
                return {'text':contents[:4096].decode('utf-8',errors='replace'),'truncated':len(contents)>4096}
            except OSError as exc:
                code=getattr(exc,'winerror',None)
                return None if code in (2,3) else {'readError':code or type(exc).__name__}
        def stages():
            candidates=[] if stage is None else [stage]
            if root.is_dir():
                candidates.extend(islice((p for p in root.iterdir() if p!=stage and p.is_dir()),3))
            return [{'name':p.name,'exists':p.is_dir(),'workerExists':(p/'update-worker.exe').is_file(),
                     'installerLog':log_excerpt(p/'update.log')} for p in candidates]
        sample('transactionExists',lambda:(root/'transaction.txt').exists())
        sample('stages',stages)
        sample('lastInstallErrorLog',lambda:log_excerpt(root/'last-install-error.log'))
        return snapshot
    def shutdown_apps():
        for h in app_windows():user.PostMessageW(h,0x10,0,0)
        wait(lambda:not app_windows(),20)
    shell.SHGetFolderPathW.argtypes=(w.HWND,c.c_int,w.HANDLE,w.DWORD,w.LPWSTR)
    buf=c.create_unicode_buffer(260);require(shell.SHGetFolderPathW(None,0x1A,None,0,buf)==0,'No actual profile directory')
    config=Path(buf.value)/'SerialCtl';backup=config.with_name('SerialCtl.upgrade-backup-'+uuid.uuid4().hex)
    moved=False;created=False;server=None;worker=None;process=None;case_process=None
    previous_version = archive_version(args.previous)
    older_version = archive_version(args.older) if args.older else None
    clients = [('previous', previous_version, args.previous)]
    if args.older:
        clients.append(('older', older_version, args.older))
    candidate_version = archive_version(args.candidate)
    validate_client_versions(previous_version, older_version, candidate_version, forward_fixture=args.forward_fixture)
    if args.forward_fixture:
        with zipfile.ZipFile(args.previous) as current, zipfile.ZipFile(args.older) as released:
            require(current.read('serialctl.exe') != released.read('serialctl.exe'),
                    'Forward fixture must test different development and released executables')
    report={'status':'RUNNING','candidateSha256':hashlib.sha256(args.candidate.read_bytes()).hexdigest(),
            'metadataSha256':hashlib.sha256(args.metadata.read_bytes()).hexdigest(),
            'previousVersion':previous_version,'olderVersion':older_version,'cases':[],
            'scope':('Development and released clients to an isolated next-version fixture; original production signature; no formal future release' if args.forward_fixture else 'Real released Windows executables; original production signature; loopback HTTP; actual per-client interaction, install and healthy restart; no physical devices or Win7 claim')}
    with zipfile.ZipFile(args.candidate) as z:
        expected_exe=hashlib.sha256(z.read('serialctl.exe')).hexdigest()
        expected_version=z.read('VERSION')
    metadata=json.loads(args.metadata.read_text(encoding='utf-8-sig'));payload=json.loads(metadata['payload'])
    require(payload['archive']['sha256']==report['candidateSha256'],'JSON does not describe exact candidate ZIP')
    require(payload['version']==candidate_version,'Signed version differs from the candidate archive VERSION')
    feed=args.output/'feed';feed.mkdir();shutil.copyfile(args.candidate,feed/args.candidate.name);shutil.copyfile(args.metadata,feed/'update.json')
    tampered=dict(metadata);tampered['signature']=('0' if metadata['signature'][0]!='0' else '1')+metadata['signature'][1:]
    (feed/'invalid.json').write_text(json.dumps(tampered),encoding='utf-8')
    requests=[]
    corrupt_archive=[False]
    archive_started=threading.Event()
    archive_ready=threading.Event();archive_ready.set()
    pause_archive=[False]
    class Handler(SimpleHTTPRequestHandler):
        def __init__(self,*a,**k):super().__init__(*a,directory=str(feed),**k)
        def do_GET(self):
            requests.append(self.path)
            bad, pause = corrupt_archive[0], pause_archive[0]
            if (bad or pause) and self.path=='/'+args.candidate.name:
                self.send_response(200);self.send_header('Content-Length',str(args.candidate.stat().st_size));self.end_headers()
                with args.candidate.open('rb') as source:
                    first=True
                    while True:
                        block=source.read(65536)
                        if not block:break
                        if first and bad:block=bytes([block[0]^1])+block[1:]
                        self.wfile.write(block)
                        if first and pause:
                            self.wfile.flush();archive_started.set()
                            require(archive_ready.wait(60),'Capsule test did not release the download')
                        first=False
                return
            super().do_GET()
        def log_message(self,*a):pass
    try:
        if config.exists():
            require(not config.is_symlink(),'Refuse linked profile')
            os.replace(config,backup);moved=True
        config.mkdir();created=True
        settings=config/'settings.ini'
        settings_marker='keep=PROFILE_CONFIG_PRESERVED'
        settings.write_bytes(('[Pet]\r\nEnabled=0\r\n[Layout]\r\nRightPanelCollapsed=1\r\n'
                              '[UpgradeFixture]\r\n'+settings_marker+'\r\n').encode('ascii'))
        (config/'command-notebook.txt').write_text('echo KEEP_UPGRADE_NOTEBOOK\r\n',encoding='utf-8')
        note=(config/'command-notebook.txt').read_bytes()
        server=ThreadingHTTPServer(('127.0.0.1',0),Handler);worker=threading.Thread(target=server.serve_forever);worker.start()
        for slot,label,archive in clients:
            expected_interaction=None
            for mode in ('invalid-signature','corrupt-archive','valid'):
                invalid=mode=='invalid-signature'
                corrupt_archive[0]=mode=='corrupt-archive'
                install=args.output/((slot+'-' if args.forward_fixture else '')+label+'-'+mode)
                root=install/'.serialctl-update';stage=None;case_process=None
                case=report['activeCase']={'from':label,'clientSlot':slot,'scenario':mode,'phase':'prepare-installation'}
                install.mkdir()
                with zipfile.ZipFile(archive) as z:
                    for name in ('serialctl.exe','plink.exe','psftp.exe','VERSION'):(install/name).write_bytes(z.read(name))
                (install/'drivers').mkdir();(install/'drivers'/'keep.txt').write_text('DRIVER_PRESERVED',encoding='ascii')
                (install/'keep-user.txt').write_text('USER_PRESERVED',encoding='ascii')
                url=f'http://127.0.0.1:{server.server_port}/'+('invalid.json' if invalid else 'update.json')
                ini=('[update]\r\nurl='+url+'\r\n').encode('ascii');(install/'update.ini').write_bytes(ini)
                original=hashlib.sha256((install/'serialctl.exe').read_bytes()).hexdigest()
                # Arm before launch: a capsule client may request the ZIP before
                # the verifier observes its main window.
                pause_archive[0]=not invalid
                archive_started.clear()
                if pause_archive[0]:archive_ready.clear()
                else:archive_ready.set()
                case.update(clientExeSha256=original,phase='start-old-client')
                start=len(requests);process=case_process=subprocess.Popen([str(install/'serialctl.exe')],cwd=install)
                window=wait(lambda:next((h for h in windows(MAIN_WINDOW_CLASS)
                                         if window_pid(h)==process.pid),None),20)
                action=update_action(window,user.GetDlgItem,class_name,text,
                                     expects_capsule=args.previous_expects_capsule and slot=='previous')
                capsule=bool(action)
                interaction='capsule' if capsule else 'confirmation'
                require(expected_interaction in (None,interaction),'Client interaction changed across cases')
                expected_interaction=interaction
                case.update(interaction=interaction,phase='check-update-metadata')
                wait(lambda:('/invalid.json' if invalid else '/update.json') in requests[start:],20)
                if capsule:
                    def no_modal():
                        require(process.poll() is None and user.IsWindowVisible(window) and user.IsWindowEnabled(window)
                                and not any(window_pid(h)==process.pid for h in windows('#32770')),
                                'Capsule client closed or displayed a modal window')
                        result=c.c_size_t()
                        require(user.SendMessageTimeoutW(window,0,0,0,2,1500,c.byref(result)),
                                'Capsule client stopped processing messages')
                    def no_install():
                        require(not (root/'transaction.txt').exists() and not list(root.glob('*/update.log'))
                                and not list(root.glob('*/update-worker.exe')),
                                'Installer started without an idle click')
                        require(hashlib.sha256((install/'serialctl.exe').read_bytes()).hexdigest()==original,
                                'Running executable was replaced before idle click')
                    def stable(expect_ready, duration=1.0):
                        until=time.monotonic()+duration
                        while time.monotonic()<until:
                            no_modal()
                            require(bool(user.IsWindowVisible(action))==expect_ready,'Unexpected capsule visibility')
                            time.sleep(.05)
                        no_install()
                    if not invalid:
                        case['phase']='observe-paused-download'
                        wait(archive_started.is_set,30)
                        stable(False,0.35)
                        if not corrupt_archive[0]:
                            case['phase']='open-cmd-during-paused-download'
                            listing=user.GetDlgItem(window,CONNECTION_LIST_ID)
                            require(listing,'Connection list is missing')
                            def connection_count():
                                return user.SendMessageW(listing,0x18b,0,0)  # LB_GETCOUNT
                            require(connection_count()==0,'Expected no sessions before opening the fixture CMD')
                            disconnect, connected_label, disconnected_label=disconnect_action(
                                window,user.GetDlgItem,class_name)
                            def cmd_session_state(label):
                                return (connection_count()==1 and user.IsWindowVisible(disconnect) and
                                        user.IsWindowEnabled(disconnect) and text(disconnect)==label)
                            cmd=user.GetDlgItem(window,CMD_ID);click(cmd,strict=True)
                            try:
                                wait(lambda:cmd_session_state(connected_label),20,
                                     message='The single CMD session did not become disconnectable during download')
                            except RuntimeError:
                                case['cmdState'] = {'sessionCount':connection_count(),
                                                    'disconnectVisible':bool(user.IsWindowVisible(disconnect)),
                                                    'disconnectEnabled':bool(user.IsWindowEnabled(disconnect)),
                                                    'expectedLabel':connected_label}
                                try: case['cmdState']['actualLabel'] = text(disconnect,250)
                                except RuntimeError: pass
                                raise
                            case['cmdUsableDuringDownload']='PASS'
                            stable(False,0.35)
                        archive_ready.set()
                        if corrupt_archive[0]:
                            case['phase']='reject-corrupt-archive'
                            status=user.GetDlgItem(window,STATUS_ID)
                            wait(lambda:'ZIP size or SHA-256 differs' in text(status),60)
                            stable(False)
                            require(not any(root.iterdir()),'Corrupt download left staged files')
                            shutdown_apps();process.wait(timeout=20);process=None
                            report['cases'].append(dict(case,corruptArchive='PASS',oldExecutablePreserved='PASS'))
                            continue
                        def capsule_ready():
                            no_modal();return user.IsWindowVisible(action)
                        case['phase']='check-ready-capsule'
                        wait(capsule_ready,60)
                        stable(True)
                        action_rect,settings_rect,theme_rect=((c.c_long*4)() for _ in range(3))
                        for control,rect in ((action,action_rect),(user.GetDlgItem(window,303),settings_rect),
                                             (user.GetDlgItem(window,104),theme_rect)):
                            require(user.IsWindowVisible(control) and user.GetWindowRect(control,c.byref(rect)),
                                    'A top-right action is missing')
                        require(action_rect[2]<settings_rect[0] and settings_rect[2]<theme_rect[0]
                                and action_rect[1]==settings_rect[1]==theme_rect[1],
                                'Capsule overlaps or is not aligned with Settings and Theme')
                        stage=wait(lambda:next(iter(root.glob('*/files/serialctl.exe')),None)).parent.parent
                        def same_stage():
                            require(list(root.glob('*/files/serialctl.exe'))==[stage/'files'/'serialctl.exe'] and
                                    hashlib.sha256((stage/'files'/'serialctl.exe').read_bytes()).hexdigest()==expected_exe and
                                    (stage/'update.json').read_bytes()==args.metadata.read_bytes() and
                                    requests[start:].count('/'+args.candidate.name)==1,
                                    'Capsule did not retain the original exact signed stage and single download')
                        same_stage()
                        case['phase']='check-busy-click'
                        click(action,strict=True)
                        wait(lambda:'再次点击 Update Restart' in text(user.GetDlgItem(window,STATUS_ID)),5)
                        stable(True)
                        require(cmd_session_state(connected_label),'Busy click disconnected CMD')
                        same_stage()
                        case['busyClickKeepsCmd']='PASS'
                        case['phase']='disconnect-and-retain-card'
                        click(disconnect,strict=True)
                        wait(lambda:cmd_session_state(disconnected_label),20,
                             message='Disconnect did not leave the single CMD card available to close')
                        stable(True)
                        same_stage()
                        case.update(retainedDisconnectedCard='PASS',noAutomaticRestart='PASS',sameStage='PASS',
                                    phase='final-idle-capsule-click')
                        status_before_click=status_text(window)
                        click(action,strict=True)
                    else:
                        case['phase']='reject-invalid-signature'
                        wait(lambda:'signature' in text(user.GetDlgItem(window,STATUS_ID)).lower(),20)
                        stable(False,2.0)
                if invalid:
                    case['phase']='reject-invalid-signature'
                    if not capsule:
                        until=time.monotonic()+2
                        while time.monotonic()<until:
                            require(process.poll() is None and user.IsWindowEnabled(window) and
                                    not any(window_pid(h)==process.pid for h in windows('#32770')),
                                    'Invalid signature blocked the legacy main window or displayed a dialog')
                            time.sleep(.05)
                    require(hashlib.sha256((install/'serialctl.exe').read_bytes()).hexdigest()==original,'Invalid signature changed the installed executable')
                    require('/'+args.candidate.name not in requests[start:],'Invalid signature downloaded a ZIP')
                    require(not (install/'.serialctl-update'/'transaction.txt').exists(),'Invalid signature started installation')
                    shutdown_apps();process.wait(timeout=20);process=None
                    report['cases'].append(dict(case,invalidSignature='PASS'));continue
                def confirmation():
                    for h in windows('#32770'):
                        if window_pid(h)!=process.pid:continue
                        title=c.create_unicode_buffer(256);user.GetWindowTextW(h,title,256)
                        if '更新' in title.value:
                            button=user.GetDlgItem(h,1)
                            if button:return button
                    return None
                if not capsule:
                    case['phase']='confirm-legacy-download'
                    button=wait(confirmation,30)
                    require('/'+args.candidate.name not in requests[start:],'Archive downloaded before user confirmation')
                    archive_ready.set()
                    click(button)
                if corrupt_archive[0]:
                    case['phase']='reject-corrupt-archive'
                    def failed_dialog():
                        for h in windows('#32770'):
                            if window_pid(h)!=process.pid:continue
                            title=c.create_unicode_buffer(256);user.GetWindowTextW(h,title,256)
                            if title.value=='更新失败':return h
                        return None
                    failed=wait(failed_dialog,60)
                    require(hashlib.sha256((install/'serialctl.exe').read_bytes()).hexdigest()==original,'Damaged ZIP replaced the old client')
                    require(not (install/'.serialctl-update'/'transaction.txt').exists(),'Damaged ZIP began installation')
                    click(user.GetDlgItem(failed,2));process.wait(timeout=20);process=None
                    report['cases'].append(dict(case,corruptArchive='PASS',oldExecutablePreserved='PASS'))
                    continue
                old_pid=process.pid
                install_deadline=time.monotonic()+180
                def wait_install(fn,message):
                    return wait(fn,max(0,install_deadline-time.monotonic()),message=message)
                def observed_log(marker):
                    paths=[stage/'update.log'] if capsule else root.glob('*/update.log')
                    for path in paths:
                        try:contents=log_bytes(path)
                        except OSError:continue  # May be absent or briefly unavailable while appended.
                        if any(line.rstrip(b'\r\n').endswith(b'Z '+marker)
                               for line in contents.splitlines(keepends=True) if line.endswith(b'\n')):
                            return path
                    return None
                if capsule:
                    case['phase']='await-installer-handoff'
                    def handed_off():
                        if process.poll() is None and 'firstPostClickStatus' not in case and window_pid(window)==old_pid:
                            status=status_text(window)
                            if status and status!=status_before_click and (
                                    '再次点击 Update Restart' in status or '更新安装未启动' in status):
                                case['firstPostClickStatus']=status
                        return observed_log(b'VERIFIED waiting for parent exit')
                    wait_install(handed_off,'No installer handoff logged in the original signed stage after the idle click')
                # Do not probe running files while the worker may acquire delete
                # access or replace them. Wait on process/UI/log evidence instead.
                case['phase']='await-old-process-exit'
                wait_install(lambda:process.poll() is not None,'Old client did not exit after the update click')
                require(process.returncode==0,f'Old client exited abnormally: {process.returncode}')
                process=None
                case['phase']='await-install-commit'
                commit_marker=b'COMMITTED '+payload['version'].encode('ascii')
                wait_install(lambda:observed_log(commit_marker),'Installer did not log COMMITTED for the signed version in this case')
                case['phase']='await-new-main-window'
                def restarted_pid():
                    return next((pid for h in app_windows()
                                 if (pid:=window_pid(h)) and pid!=old_pid),None)
                case['restartedPid']=wait(restarted_pid,30,message='No visible SerialCtl main window with a new PID after commit')
                case['phase']='verify-installed-files'
                require(hashlib.sha256((install/'serialctl.exe').read_bytes()).hexdigest()==expected_exe,
                        'Installed executable SHA-256 differs from the candidate ZIP after commit')
                require((install/'VERSION').read_bytes()==expected_version,
                        'Installed VERSION bytes differ from the candidate ZIP after commit')
                if capsule:
                    case['phase']='verify-single-installer'
                    logs=list(root.glob('*/update.log'))
                    contents=log_bytes(logs[0]) if logs==[stage/'update.log'] else b''
                    require(len(contents)<=65536 and
                            contents.count(b'VERIFIED waiting for parent exit')==1 and
                            contents.count(commit_marker)==1,
                            'Expected exactly one installer handoff and commit in the original stage')
                    case['singleInstaller']='PASS'
                case['phase']='verify-preserved-data'
                require((install/'update.ini').read_bytes()==ini,'Update URL changed')
                settings_bytes=settings.read_bytes()
                require(any(settings_marker.encode(encoding) in settings_bytes for encoding in ('ascii','utf-16-le')),
                        'Profile settings marker was lost')
                require((config/'command-notebook.txt').read_bytes()==note,'Notebook changed')
                require((install/'drivers'/'keep.txt').read_text()=='DRIVER_PRESERVED','Driver data changed')
                require((install/'keep-user.txt').read_text()=='USER_PRESERVED','Unapproved user file changed')
                case['phase']='close-upgraded-client'
                shutdown_apps()
                report['cases'].append(dict(case,signature='PASS',installation='PASS',healthyRestart='PASS',configurationAndNotebook='PASS',driverAndUserFiles='PASS'))
        del report['activeCase']
        report['status']='PASS'
    except Exception as exc:
        report['status']='FAIL';report['error']=str(exc)
        if 'activeCase' in report:
            try:report['activeCase']['failureSnapshot']=failure_snapshot(case_process,root,stage)
            except Exception as diagnostic_error:
                report['activeCase']['snapshotError']=type(diagnostic_error).__name__
        raise
    finally:
        archive_ready.set()
        try:shutdown_apps()
        except Exception:pass
        try:
            if process and process.poll() is None:process.terminate();process.wait(timeout=10)
            if server:server.shutdown();server.server_close()
            if worker:worker.join(timeout=5)
            if created and config.exists():shutil.rmtree(config)
            if moved:os.replace(backup,config)
        except Exception as exc:
            report['cleanupError']=str(exc)
            if report['status']!='FAIL':
                report['status']='FAIL';report['error']=str(exc)
                raise
        finally:
            report['requests']=requests
            # Emit the receipt even if writing it to disk fails. Do not mask the
            # original test failure with a secondary receipt write error.
            try:
                (args.output/'upgrade-result.json').write_text(json.dumps(report,indent=2),encoding='utf-8')
            except OSError as exc:
                report['receiptWriteError']=str(exc)
                if report['status']!='FAIL':
                    report['status']='FAIL';report['error']=str(exc)
                    raise
            finally:
                print(json.dumps(report))

if __name__=='__main__':main()
