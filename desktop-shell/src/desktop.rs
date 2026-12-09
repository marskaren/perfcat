use crate::supervisor::{Bridge, HostStatus, LaunchConfig, pending_background_jobs};
use serde_json::{json, Value};
use std::{path::{Path, PathBuf}, sync::{Arc, atomic::{AtomicBool, AtomicU64, Ordering}}};
use tauri::{Emitter, Manager, State};
use tauri_plugin_dialog::DialogExt;
use std::io::Write;

#[tauri::command]
async fn core_command(command: Value, state: State<'_, Bridge>) -> Result<Value, String> {
    let bridge = state.inner().clone();
    tauri::async_runtime::spawn_blocking(move || bridge.command(command)).await.map_err(|e| e.to_string())?
}
#[tauri::command]
async fn subscribe_snapshot(state: State<'_, Bridge>) -> Result<Value, String> {
    let bridge = state.inner().clone();
    tauri::async_runtime::spawn_blocking(move || bridge.subscribe_snapshot()).await.map_err(|e| e.to_string())?
}
#[tauri::command]
fn host_status(state: State<'_, Bridge>) -> HostStatus { state.status() }
#[tauri::command]
async fn record_start_timing(app: tauri::AppHandle, timing: Value) -> Result<(), String> {
    crate::start_timing::validate(&timing).map_err(str::to_owned)?;
    tauri::async_runtime::spawn_blocking(move || audit(&app,"ui_start_timing",timing)).await.map_err(|e|e.to_string())
}
#[tauri::command]
fn request_exit(app: tauri::AppHandle, state: State<'_, Bridge>) -> Result<(), String> {
    audit(&app,"frontend_request_exit",json!({"lifecycle":state.snapshot()["lifecycle"]}));
    state.request_exit()
}
#[tauri::command]
fn restart_core(state: State<'_, Bridge>) -> Result<(), String> { state.restart() }
#[tauri::command]
fn close_dialog_ack(request_id: String, state: State<'_, CloseHandshake>) -> Result<(), String> {
    let id = request_id.parse::<u64>().map_err(|_| "关闭请求标识无效".to_string())?;
    let _ = state.0.compare_exchange(id, 0, Ordering::AcqRel, Ordering::Acquire);
    Ok(())
}
#[tauri::command]
async fn select_directory(app: tauri::AppHandle) -> Result<Option<String>, String> {
    tauri::async_runtime::spawn_blocking(move || app.dialog().file().set_title("选择保存目录").blocking_pick_folder()
        .map(|file| file.into_path().map(|path| path.to_string_lossy().to_string()).map_err(|e| e.to_string())).transpose())
        .await.map_err(|e| e.to_string())?
}
#[tauri::command]
async fn select_archive_file(app: tauri::AppHandle) -> Result<Option<String>, String> {
    tauri::async_runtime::spawn_blocking(move || app.dialog().file().set_title("导入 PerfCat 数据包").add_filter("PerfCat 数据包", &["aprof"]).blocking_pick_file()
        .map(|file| file.into_path().map(|path| path.to_string_lossy().to_string()).map_err(|e| e.to_string())).transpose())
        .await.map_err(|e| e.to_string())?
}

fn owned_query(bridge: &Bridge, name: &str, payload: Value) -> Result<Value, String> {
    static NEXT: AtomicU64 = AtomicU64::new(1);
    let snapshot = bridge.snapshot();
    let response = bridge.command(json!({"type":"command","protocol_version":1,"core_instance_id":snapshot["core_instance_id"],"command_id":format!("host-owned-{}",NEXT.fetch_add(1,Ordering::Relaxed)),"session_id":snapshot["session"]["id"],"expected_control_revision":snapshot["control_revision"],"target_generation":snapshot["target_generation"],"name":name,"payload":payload}))?;
    if response["ok"] != true { return Err(response["error"]["message"].as_str().unwrap_or("读取失败").into()); }
    Ok(response["result"].clone())
}

#[cfg(windows)]
fn open_in_shell(path: &Path, error_message: &str) -> Result<(), String> {
    use std::os::windows::ffi::OsStrExt;
    #[link(name="shell32")]
    extern "system" { fn ShellExecuteW(hwnd:isize,verb:*const u16,file:*const u16,parameters:*const u16,directory:*const u16,show:i32)->isize; }
    let wide:Vec<u16>=path.as_os_str().encode_wide().chain(Some(0)).collect();
    let verb:Vec<u16>="open\0".encode_utf16().collect();
    let result=unsafe{ShellExecuteW(0,verb.as_ptr(),wide.as_ptr(),std::ptr::null(),std::ptr::null(),1)};
    if result<=32{return Err(error_message.into());}
    Ok(())
}

#[tauri::command]
async fn open_export(job_id: String, kind: String, state: State<'_, Bridge>) -> Result<(), String> {
    let bridge=state.inner().clone();
    tauri::async_runtime::spawn_blocking(move || {
        let result=owned_query(&bridge,"get_export",json!({"job_id":job_id}))?;
        let path=crate::published::export_path(&result,&kind)?;
        #[cfg(windows)]
        open_in_shell(&path,"系统未能打开报告，请检查文件关联")?;
        Ok(())
    }).await.map_err(|e|e.to_string())?
}

#[tauri::command]
async fn open_save_directory(state: State<'_, Bridge>) -> Result<(), String> {
    let bridge=state.inner().clone();
    tauri::async_runtime::spawn_blocking(move || {
        let snapshot=bridge.snapshot();
        let path=crate::published::save_directory_path(&snapshot)?;
        #[cfg(windows)]
        open_in_shell(&path,"系统未能打开本地数据目录")?;
        Ok(())
    }).await.map_err(|e|e.to_string())?
}

#[tauri::command]
async fn adb_status(paths: State<'_, HostPaths>) -> Result<crate::diagnostics::AdbStatus, String> {
    let adb = paths.adb.clone();
    tauri::async_runtime::spawn_blocking(move || crate::diagnostics::check_adb_status(adb.as_deref()))
        .await.map_err(|e| e.to_string())
}

#[tauri::command]
async fn export_diagnostics_bundle(
    app: tauri::AppHandle,
    state: State<'_, Bridge>,
    paths: State<'_, HostPaths>,
) -> Result<crate::diagnostics::DiagnosticsBundleResult, String> {
    let bridge = state.inner().clone();
    let data_dir = paths.data_dir.clone();
    let reports_dir = paths.reports_dir.clone();
    let adb = paths.adb.clone();
    tauri::async_runtime::spawn_blocking(move || {
        let snapshot = bridge.snapshot();
        let host = serde_json::to_value(bridge.status()).unwrap_or(Value::Null);
        let adb_info = crate::diagnostics::check_adb_status(adb.as_deref());
        let result = crate::diagnostics::export_diagnostics_bundle(&data_dir, &reports_dir, &snapshot, &host, &adb_info)?;
        audit(&app, "export_diagnostics_bundle", json!({"files": result.files.len()}));
        Ok(result)
    }).await.map_err(|e| e.to_string())?
}

#[tauri::command]
async fn open_diagnostics_directory(paths: State<'_, HostPaths>) -> Result<(), String> {
    let dir = paths.reports_dir.clone();
    tauri::async_runtime::spawn_blocking(move || {
        std::fs::create_dir_all(&dir).map_err(|e| format!("无法创建或访问诊断输出目录：{e}"))?;
        #[cfg(windows)]
        open_in_shell(&dir, "系统未能打开诊断日志包目录")?;
        Ok(())
    }).await.map_err(|e| e.to_string())?
}

#[tauri::command]
async fn read_screenshot(record_id: String, attachment_id: String, state: State<'_, Bridge>) -> Result<String,String> {
    let bridge=state.inner().clone();
    tauri::async_runtime::spawn_blocking(move || {
        let attachment=owned_query(&bridge,"get_attachment",json!({"record_id":record_id,"attachment_id":attachment_id}))?;
        if attachment["kind"]!="screenshot" {return Err("只可预览截图附件".into());}
        let path=attachment["local_path"].as_str().ok_or("附件路径缺失")?;
        if std::fs::metadata(path).map_err(|e|e.to_string())?.len()>32*1024*1024 {return Err("截图超过预览预算".into());}
        let bytes=std::fs::read(path).map_err(|e|e.to_string())?;
        if !bytes.starts_with(b"\x89PNG\r\n\x1a\n") {return Err("截图格式无效".into());}
        Ok(format!("data:image/png;base64,{}",crate::published::base64(&bytes)))
    }).await.map_err(|e|e.to_string())?
}

fn existing(paths: impl IntoIterator<Item=PathBuf>) -> Option<PathBuf> { paths.into_iter().find(|path| path.is_file()) }
fn env_path(name: &str) -> Option<PathBuf> { std::env::var_os(name).map(PathBuf::from) }
fn from_path(executable: &str) -> Option<PathBuf> { std::env::var_os("PATH").and_then(|paths| std::env::split_paths(&paths).map(|path| path.join(executable)).find(|path| path.is_file())) }

fn launch_config(app: &tauri::AppHandle) -> Result<LaunchConfig, String> {
    let repo = Path::new(env!("CARGO_MANIFEST_DIR")).parent().unwrap();
    let executable_dir = std::env::current_exe().map_err(|e| e.to_string())?.parent().unwrap().to_owned();
    let resources = app.path().resource_dir().map_err(|e| e.to_string())?;
    let repository_binary = executable_dir.starts_with(repo.join("desktop-shell/target"));
    let development_override = |name| if repository_binary { env_path(name) } else { None };
    let dev_core = || if repository_binary { existing([repo.join("build/windows/core/perfcat-core.exe"), repo.join("build/core/perfcat-core.exe"), repo.join("build/core/Release/perfcat-core.exe"), repo.join("build/perfcat-core.exe")]) } else { None };
    let core = development_override("PERFCAT_CORE_PATH").or_else(dev_core).or_else(|| existing([
        resources.join("bin/perfcat-core.exe"), executable_dir.join("bin/perfcat-core.exe"),
    ])).unwrap_or_else(|| resources.join("bin/perfcat-core.exe"));
    let adb = development_override("PERFCAT_ADB_PATH").or_else(|| existing([resources.join("platform-tools/adb.exe"), executable_dir.join("platform-tools/adb.exe")])).or_else(|| if repository_binary {from_path("adb.exe")} else {None});
    let dev_helper = || if repository_binary { existing([repo.join("android-helper/build/android-arm64/perfcat-helper"), repo.join("build/android-helper/perfcat-helper"), repo.join("android-helper/build-android/perfcat-helper")]) } else {None};
    let helper = development_override("PERFCAT_HELPER_PATH").or_else(dev_helper).or_else(|| existing([
        resources.join("android/perfcat-helper"), executable_dir.join("android/perfcat-helper"),
    ]));
    let data_dir = env_path("PERFCAT_DATA_DIR").unwrap_or(app.path().app_local_data_dir().map_err(|e| e.to_string())?.join("records"));
    Ok(LaunchConfig { core, adb, helper, data_dir })
}

#[derive(Clone)]
struct ExitPermit(Arc<AtomicBool>);
struct CloseHandshake(Arc<AtomicU64>);
struct HostPaths { data_dir: PathBuf, adb: Option<PathBuf>, reports_dir: PathBuf }
struct HostAudit { path: PathBuf, lock: std::sync::Mutex<()> }
fn audit(app: &tauri::AppHandle, event: &str, details: Value) {
    let Some(audit) = app.try_state::<HostAudit>() else {return};
    let Ok(_guard) = audit.lock.lock() else {return};
    if let Some(parent)=audit.path.parent() { let _=std::fs::create_dir_all(parent); }
    if audit.path.metadata().is_ok_and(|m|m.len()>2*1024*1024) {
        let previous=audit.path.with_extension("previous.jsonl");
        let _=std::fs::remove_file(&previous);
        if std::fs::rename(&audit.path,&previous).is_err() { return; }
    }
    if let Ok(mut file)=std::fs::OpenOptions::new().create(true).append(true).open(&audit.path) {
        let _=writeln!(file,"{}",json!({"host_elapsed_ms":crate::windows_job::elapsed_ms().to_string(),"host_pid":std::process::id(),"event":event,"details":details}));
    }
}

fn begin_close(app: &tauri::AppHandle) {
    static NEXT_CLOSE: AtomicU64 = AtomicU64::new(1);
    let id = NEXT_CLOSE.fetch_add(1, Ordering::Relaxed);
    let bridge = app.state::<Bridge>().inner().clone();
    let snapshot = bridge.snapshot();
    let has_work = matches!(snapshot["lifecycle"].as_str(), Some("starting"|"recording"|"stopping"|"saving")) || pending_background_jobs(&snapshot);
    audit(app,"native_close_request",json!({"has_work":has_work,"lifecycle":snapshot["lifecycle"],"host_status":bridge.status()}));
    if !has_work { let _ = bridge.request_exit(); return; }
    let pending = app.state::<CloseHandshake>().0.clone();
    pending.store(id, Ordering::Release);
    let _ = app.emit("host://close-requested", json!({"request_id":id.to_string(),"snapshot":snapshot,"host_status":bridge.status()}));
    let native_app = app.clone();
    tauri::async_runtime::spawn_blocking(move || {
        std::thread::sleep(std::time::Duration::from_millis(1500));
        if pending.compare_exchange(id, 0, Ordering::AcqRel, Ordering::Acquire).is_err() { return; }
        if native_app.state::<ExitPermit>().0.load(Ordering::Acquire) { return; }
        audit(&native_app,"native_close_fallback",json!({"request_id":id.to_string()}));
        let confirmed = native_app.dialog().message("页面暂时没有响应。可以结束并保存当前测试，并等待导出、导入和记录维护完成后退出；也可以继续使用。保存失败时会保留可恢复记录。")
            .title("PerfCat · 退出确认")
            .buttons(tauri_plugin_dialog::MessageDialogButtons::OkCancelCustom("结束并保存后退出".into(),"继续使用".into()))
            .blocking_show();
        audit(&native_app,"native_close_choice",json!({"confirmed":confirmed}));
        if confirmed { let _ = bridge.request_exit(); }
    });
}
pub fn run() {
    let builder = tauri::Builder::default()
        .plugin(tauri_plugin_single_instance::init(|app, _, _| {
            if let Some(window) = app.get_webview_window("main") { let _ = window.unminimize(); let _ = window.set_focus(); }
        }))
        .plugin(tauri_plugin_dialog::init())
        .manage(ExitPermit(Arc::new(AtomicBool::new(false))))
        .manage(CloseHandshake(Arc::new(AtomicU64::new(0))))
        .invoke_handler(tauri::generate_handler![core_command,subscribe_snapshot,host_status,request_exit,restart_core,select_directory,select_archive_file,close_dialog_ack,open_export,open_save_directory,adb_status,export_diagnostics_bundle,open_diagnostics_directory,read_screenshot,record_start_timing])
        .setup(|app| {
            let handle = app.handle().clone();
            let config = launch_config(&handle).map_err(std::io::Error::other)?;
            let reports_dir = std::env::current_exe().map_err(std::io::Error::other)?.parent().ok_or_else(|| std::io::Error::other("程序目录不可用"))?.join("reports");
            app.manage(HostPaths { data_dir: config.data_dir.clone(), adb: config.adb.clone(), reports_dir });
            app.manage(HostAudit {path:config.data_dir.join("diagnostics/host.jsonl"),lock:std::sync::Mutex::new(())});
            audit(&handle,"host_started",json!({"embedded_frontend":!tauri::is_dev(),"core_path":config.core,"adb_path":config.adb,"helper_path":config.helper,"data_dir":config.data_dir}));
            let event_app = handle.clone();
            let bridge = Bridge::spawn(config, move |name, value| {
                if name.starts_with("host://") {audit(&event_app,name,value.clone());}
                if name == "host://exit-ready" {
                    event_app.state::<ExitPermit>().0.store(true, Ordering::Release);
                    event_app.exit(0);
                } else { let _ = event_app.emit(name, value); }
            });
            app.manage(bridge.clone());
            #[cfg(windows)]
            if let Some(window) = app.get_webview_window("main") { install_power_notifications(&window, bridge)?; }
            Ok(())
        })
        .on_window_event(|window, event| {
            if let tauri::WindowEvent::CloseRequested { api, .. } = event {
                if window.state::<ExitPermit>().0.load(Ordering::Acquire) { return; }
                api.prevent_close();
                begin_close(window.app_handle());
            }
        });
    let app = builder.build(tauri::generate_context!()).expect("无法启动 PerfCat 桌面窗口");
    app.run(|handle, event| {
        if let tauri::RunEvent::ExitRequested { api, .. } = event {
            audit(handle,"runtime_exit_requested",json!({"permitted":handle.state::<ExitPermit>().0.load(Ordering::Acquire)}));
            if !handle.state::<ExitPermit>().0.load(Ordering::Acquire) {
                api.prevent_exit();
                begin_close(handle);
            }
        }
    });
}

#[cfg(windows)]
fn install_power_notifications(window: &tauri::WebviewWindow, bridge: Bridge) -> Result<(), Box<dyn std::error::Error>> {
    use std::ffi::c_void;
    type Hwnd = *mut c_void;
    type SubclassProc = unsafe extern "system" fn(Hwnd,u32,usize,isize,usize,usize)->isize;
    #[link(name="comctl32")]
    extern "system" {
        fn SetWindowSubclass(hwnd: Hwnd, proc: SubclassProc, id: usize, data: usize) -> i32;
        fn RemoveWindowSubclass(hwnd: Hwnd, proc: SubclassProc, id: usize) -> i32;
        fn DefSubclassProc(hwnd: Hwnd, msg: u32, wparam: usize, lparam: isize) -> isize;
    }
    unsafe extern "system" fn callback(hwnd:Hwnd,msg:u32,wparam:usize,lparam:isize,id:usize,data:usize)->isize {
        if msg == 0x0218 { // WM_POWERBROADCAST: do not block the window/system power transition.
            let bridge = &*(data as *const Bridge);
            match wparam { 0x0004 => bridge.power_changed(false), 0x0007|0x0012 => bridge.power_changed(true), _ => {} }
        }
        if msg == 0x0082 { // WM_NCDESTROY
            RemoveWindowSubclass(hwnd, callback, id);
            drop(Box::from_raw(data as *mut Bridge));
        }
        DefSubclassProc(hwnd,msg,wparam,lparam)
    }
    let hwnd = window.hwnd()?.0;
    let pointer = Box::into_raw(Box::new(bridge));
    if unsafe { SetWindowSubclass(hwnd, callback, 0x5046, pointer as usize) } == 0 {
        unsafe { drop(Box::from_raw(pointer)); }
        return Err(Box::new(std::io::Error::last_os_error()));
    }
    Ok(())
}
