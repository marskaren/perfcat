use crate::{protocol::{read_frame, validate_command, write_frame}, windows_job::{elapsed_ms, hide_console, PrivateJob}};
use serde::{Deserialize, Serialize};
use serde_json::{json, Value};
use std::{collections::{HashMap, VecDeque}, fs::{self, OpenOptions}, io::{Read, Write}, path::PathBuf, process::{Child, Command, Stdio}, sync::{mpsc::{self, Receiver, SyncSender, TryRecvError}, Arc, Condvar, Mutex, RwLock}, thread, time::Duration};

const COMMAND_CAPACITY: usize = 32;
const INCOMING_CAPACITY: usize = 32;
const HEARTBEAT_MS: u64 = 1_000;
const LOSS_MS: u64 = 5_000;
const GRACEFUL_MS: u64 = 5_000;
const COMMAND_TIMEOUT_MS: u64 = 25_000;

#[derive(Clone, Debug)]
pub struct LaunchConfig {
    pub core: PathBuf,
    pub adb: Option<PathBuf>,
    pub helper: Option<PathBuf>,
    pub data_dir: PathBuf,
}

#[derive(Clone, Debug, Serialize, Deserialize)]
pub struct HostStatus {
    pub phase: String,
    pub reason: String,
    pub core_instance_id: Option<String>,
    pub restart_count: u32,
    pub adb_server_job_verified: bool,
}
impl Default for HostStatus {
    fn default() -> Self { Self { phase: "starting".into(), reason: "正在启动采集核心".into(), core_instance_id: None, restart_count: 0, adb_server_job_verified: false } }
}
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct DisplayForwardTiming {
    pub core_instance_id: String,
    pub source_kind: String,
    pub command_id: Option<String>,
    pub control_revision: String,
    pub event_sequence: String,
    pub rust_received_ms: u64,
    pub rust_emitted_ms: u64,
    pub coalesced: bool,
}
#[derive(Clone, Debug, Default)]
struct Projection { status: HostStatus, snapshot: Value, recent_timings: VecDeque<DisplayForwardTiming> }
struct DisplayForwarder {
    last_display_emit: u64,
    coalesced: Option<(Value, u64, String, Option<String>)>,
}
impl DisplayForwarder {
    fn new(now: u64) -> Self { Self { last_display_emit: now, coalesced: None } }
    #[cfg(test)]
    fn has_pending(&self) -> bool { self.coalesced.is_some() }
    fn next_wait_ms(&self, now: u64) -> Option<u64> {
        self.coalesced.as_ref().map(|_| self.last_display_emit.saturating_add(100).saturating_sub(now))
    }
    fn submit(&mut self, event: Value, previous: &Value, received_ms: u64, source_kind: &str, command_id: Option<String>, projection: &RwLock<Projection>, sink: &EventSink) -> Option<DisplayForwardTiming> {
        let mut pending_event = self.coalesced.take().map(|(ev, _, _, _)| ev);
        if let Some(immediate) = display_event(event, previous, &mut pending_event) {
            let emitted_ms = elapsed_ms();
            let timing = record_display_timing(projection, &immediate, received_ms, emitted_ms, source_kind, command_id);
            sink("core://event", immediate);
            Some(timing)
        } else {
            if let Some(ev) = pending_event {
                self.coalesced = Some((ev, received_ms, source_kind.to_string(), command_id));
            }
            None
        }
    }
    fn flush_due(&mut self, now: u64, projection: &RwLock<Projection>, sink: &EventSink) -> Option<DisplayForwardTiming> {
        if now.saturating_sub(self.last_display_emit) >= 100 {
            let result = if let Some((event, received_ms, source_kind, command_id)) = self.coalesced.take() {
                let emitted_ms = elapsed_ms();
                let timing = record_display_timing(projection, &event, received_ms, emitted_ms, &source_kind, command_id);
                sink("core://event", event);
                Some(timing)
            } else {
                None
            };
            self.last_display_emit = now;
            return result;
        }
        None
    }
}
struct WakeSignal {
    seq: Mutex<u64>,
    cv: Condvar,
}
impl WakeSignal {
    fn new() -> Self { Self { seq: Mutex::new(0), cv: Condvar::new() } }
    fn snapshot(&self) -> u64 { *self.seq.lock().unwrap() }
    fn notify(&self) {
        *self.seq.lock().unwrap() += 1;
        self.cv.notify_all();
    }
    fn wait_timeout_or_change(&self, observed: u64, timeout: Duration) -> bool {
        let guard = self.seq.lock().unwrap();
        if *guard != observed { return true; }
        if timeout.is_zero() { return false; }
        let (guard, _) = self.cv.wait_timeout_while(guard, timeout, |seq| *seq == observed).unwrap();
        *guard != observed
    }
}
type EventSink = Arc<dyn Fn(&str, Value) + Send + Sync>;
type Reply = mpsc::Sender<Result<Value, String>>;
enum Request { Command(Value, Reply), Exit, Power(bool), Restart }

#[derive(Clone)]
pub struct Bridge { sender: SyncSender<Request>, projection: Arc<RwLock<Projection>>, wake: Arc<WakeSignal> }
impl Bridge {
    pub fn spawn(config: LaunchConfig, sink: impl Fn(&str, Value) + Send + Sync + 'static) -> Self {
        let (sender, receiver) = mpsc::sync_channel(COMMAND_CAPACITY);
        let projection = Arc::new(RwLock::new(Projection::default()));
        let wake = Arc::new(WakeSignal::new());
        let actor_projection = projection.clone();
        let actor_wake = wake.clone();
        let sink = Arc::new(sink);
        thread::Builder::new().name("perfcat-supervisor".into()).spawn(move || supervise(config, receiver, actor_projection, actor_wake, sink)).expect("supervisor thread");
        Self { sender, projection, wake }
    }
    pub fn status(&self) -> HostStatus { self.projection.read().unwrap().status.clone() }
    pub fn snapshot(&self) -> Value { self.projection.read().unwrap().snapshot.clone() }
    pub fn last_display_timing(&self) -> Option<DisplayForwardTiming> { self.projection.read().unwrap().recent_timings.back().cloned() }
    pub fn display_timing_for(&self, core_instance_id: &str, source_kind: &str, event_sequence: &str, command_id: Option<&str>) -> Option<DisplayForwardTiming> {
        lookup_display_timing(&self.projection.read().unwrap(), core_instance_id, source_kind, event_sequence, command_id)
    }
    pub fn command(&self, value: Value) -> Result<Value, String> {
        validate_command(&value)?;
        let (tx, rx) = mpsc::channel();
        self.sender.try_send(Request::Command(value, tx)).map_err(|_| "控制队列繁忙，请稍后重试".to_string())?;
        self.wake.notify();
        rx.recv_timeout(Duration::from_millis(COMMAND_TIMEOUT_MS + 1_000)).map_err(|_| "Core 命令超时；请查看采集状态与恢复记录".to_string())?
    }
    pub fn subscribe_snapshot(&self) -> Result<Value, String> {
        let snapshot = self.snapshot();
        if !snapshot.is_object() { return Err(self.status().reason); }
        let response = self.command(internal_command(&snapshot, "subscribe_snapshot", format!("host-subscribe-{}", unique_id())))?;
        if response["ok"] == true { Ok(response["result"].clone()) } else { Err(response["error"]["message"].as_str().unwrap_or("同步失败").into()) }
    }
    pub fn request_exit(&self) -> Result<(), String> { self.sender.try_send(Request::Exit).map_err(|_| "控制队列繁忙".to_string())?; self.wake.notify(); Ok(()) }
    pub fn power_changed(&self, resumed: bool) { if self.sender.try_send(Request::Power(resumed)).is_ok() { self.wake.notify(); } }
    pub fn restart(&self) -> Result<(), String> { self.sender.try_send(Request::Restart).map_err(|_| "控制队列繁忙".to_string())?; self.wake.notify(); Ok(()) }
}
fn unique_id() -> u64 { use std::sync::atomic::{AtomicU64, Ordering}; static ID: AtomicU64 = AtomicU64::new(1); ID.fetch_add(1, Ordering::Relaxed) }
fn internal_command(snapshot: &Value, name: &str, id: String) -> Value {
    json!({"type":"command","protocol_version":1,"core_instance_id":snapshot["core_instance_id"],"command_id":id,"session_id":snapshot["session"]["id"],"expected_control_revision":snapshot["control_revision"].as_str().unwrap_or("0"),"target_generation":snapshot["target_generation"].as_str().unwrap_or("0"),"name":name,"payload":{}})
}
fn display_event(mut event: Value, previous: &Value, pending: &mut Option<Value>) -> Option<Value> {
    if event["event_name"] != "snapshot" || previous["control_revision"] != event["control_revision"] {
        *pending = None;
        return Some(event);
    }
    if pending.is_some() { event["coalesced"] = json!(true); }
    *pending = Some(event);
    None
}
fn lookup_display_timing(projection: &Projection, core_instance_id: &str, source_kind: &str, event_sequence: &str, command_id: Option<&str>) -> Option<DisplayForwardTiming> {
    projection.recent_timings.iter().rev().find(|t| {
        t.core_instance_id == core_instance_id
            && t.source_kind == source_kind
            && t.event_sequence == event_sequence
            && t.command_id.as_deref() == command_id
    }).cloned()
}
fn reset_projection_state(projection: &RwLock<Projection>) {
    let mut p = projection.write().unwrap();
    p.status.core_instance_id = None;
    p.snapshot = Value::Null;
    p.recent_timings.clear();
}
fn record_display_timing(projection: &RwLock<Projection>, event: &Value, received_ms: u64, emitted_ms: u64, source_kind: &str, command_id: Option<String>) -> DisplayForwardTiming {
    let core_instance_id = event["core_instance_id"].as_str()
        .or_else(|| event["snapshot"]["core_instance_id"].as_str())
        .unwrap_or("")
        .to_string();
    let timing = DisplayForwardTiming {
        core_instance_id,
        source_kind: source_kind.to_string(),
        command_id,
        control_revision: event["control_revision"].as_str().unwrap_or("").into(),
        event_sequence: event["event_sequence"].as_str().unwrap_or("").into(),
        rust_received_ms: received_ms,
        rust_emitted_ms: emitted_ms,
        coalesced: event["coalesced"] == true,
    };
    let mut guard = projection.write().unwrap();
    guard.recent_timings.push_back(timing.clone());
    while guard.recent_timings.len() > 64 { guard.recent_timings.pop_front(); }
    timing
}
fn snapshot_event(snapshot: &Value) -> Value {
    json!({"type":"event","protocol_version":1,"core_instance_id":snapshot["core_instance_id"],"session_id":snapshot["session"]["id"],"control_revision":snapshot["control_revision"],"event_sequence":snapshot["event_sequence"],"event_name":"snapshot","snapshot":snapshot})
}

#[derive(Debug, PartialEq, Eq)]
pub enum WatchdogDecision { Healthy, GracefulExit, Terminate }
#[derive(Debug)]
pub struct Watchdog { last_response: u64, failed_at: Option<u64> }
impl Watchdog {
    pub fn new(now: u64) -> Self { Self { last_response: now, failed_at: None } }
    pub fn response(&mut self, now: u64) { if self.failed_at.is_none() { self.last_response = now; } }
    pub fn resumed(&mut self, now: u64) { if self.failed_at.is_none() { self.last_response = now; } }
    pub fn check(&mut self, now: u64) -> WatchdogDecision {
        if let Some(failed) = self.failed_at {
            if now.saturating_sub(failed) >= GRACEFUL_MS { WatchdogDecision::Terminate } else { WatchdogDecision::GracefulExit }
        } else if now.saturating_sub(self.last_response) >= LOSS_MS {
            self.failed_at = Some(now); WatchdogDecision::GracefulExit
        } else { WatchdogDecision::Healthy }
    }
}

struct Process {
    child: Child,
    job: PrivateJob,
    incoming: Receiver<Result<(Value, u64), String>>,
    writer: SyncSender<Value>,
}
impl Drop for Process { fn drop(&mut self) { self.job.terminate(); let _ = self.child.kill(); let _ = self.child.wait(); } }

fn launch(config: &LaunchConfig, wake: Arc<WakeSignal>) -> Result<Process, String> {
    if !config.core.is_file() { return Err(format!("找不到采集核心：{}，请修复安装或重新构建", config.core.display())); }
    fs::create_dir_all(&config.data_dir).map_err(|e| format!("无法创建数据目录：{e}"))?;
    let job = PrivateJob::new().map_err(|e| format!("无法建立 Core 进程隔离：{e}"))?;
    // This process is deliberately created BEFORE Core is assigned to its private Job.
    // Never start or kill the shared server from a process inside the private Job.
    if let Some(adb) = &config.adb {
        let mut command = Command::new(adb);
        command.arg("start-server").stdin(Stdio::null()).stdout(Stdio::null()).stderr(Stdio::null());
        hide_console(&mut command);
        let mut startup = command.spawn().map_err(|e| format!("ADB 无法启动：{e}"))?;
        let deadline = elapsed_ms() + 10_000;
        loop {
            if let Some(status) = startup.try_wait().map_err(|e| e.to_string())? {
                if !status.success() { return Err("ADB server 启动失败，请检查本机 ADB 安装".into()); }
                break;
            }
            if elapsed_ms() >= deadline { let _ = startup.kill(); let _ = startup.wait(); return Err("ADB server 启动超时".into()); }
            thread::sleep(Duration::from_millis(20));
        }
        job.verify_adb_server_excluded().map_err(|e| format!("ADB 隔离检查失败：{e}"))?;
    }
    let mut command = Command::new(&config.core);
    let reports_dir = std::env::current_exe().map_err(|e| e.to_string())?.parent().ok_or("程序目录不可用")?.join("reports");
    command.arg("--reports-dir").arg(reports_dir);
    command.arg("--data-dir").arg(&config.data_dir).stdin(Stdio::piped()).stdout(Stdio::piped()).stderr(Stdio::piped());
    // Missing ADB still permits offline history. Never let a PATH fallback create
    // a shared server from inside the Core Job.
    command.arg("--adb").arg(config.adb.as_deref().unwrap_or(std::path::Path::new("__perfcat_missing_adb__")));
    if let Some(helper) = &config.helper { command.arg("--helper").arg(helper); }
    let mut child = job.spawn(&mut command).map_err(|e| format!("Core 启动失败：{e}"))?;
    let mut stdout = child.stdout.take().ok_or("Core stdout 不可用")?;
    let mut stdin = child.stdin.take().ok_or("Core stdin 不可用")?;
    let mut stderr = child.stderr.take().ok_or("Core stderr 不可用")?;
    let (incoming_tx, incoming) = mpsc::sync_channel(INCOMING_CAPACITY);
    let failure_tx = incoming_tx.clone();
    let reader_wake = wake.clone();
    thread::spawn(move || loop {
        let frame = read_frame(&mut stdout).map(|v| (v, elapsed_ms())).map_err(|e| e.to_string());
        let failed = frame.is_err();
        let sent = incoming_tx.send(frame).is_ok();
        reader_wake.notify();
        if !sent || failed { break; }
    });
    let (writer, outgoing) = mpsc::sync_channel::<Value>(COMMAND_CAPACITY);
    thread::spawn(move || while let Ok(command) = outgoing.recv() {
        if let Err(error) = write_frame(&mut stdin, &command) { let _ = failure_tx.send(Err(error.to_string())); wake.notify(); break; }
    });
    let log_dir = config.data_dir.join("diagnostics");
    thread::spawn(move || {
        let _ = fs::create_dir_all(&log_dir);
        let path = log_dir.join("core.stderr.log");
        if path.metadata().map(|m| m.len() >= 2 * 1024 * 1024).unwrap_or(false) {
            let _ = fs::rename(&path, log_dir.join("core.stderr.previous.log"));
        }
        let mut file = OpenOptions::new().create(true).append(true).open(&path).ok();
        let mut written = path.metadata().map(|m| m.len()).unwrap_or(0);
        let mut bytes = [0u8; 4096];
        while let Ok(count) = stderr.read(&mut bytes) {
            if count == 0 { break; }
            if written < 2 * 1024 * 1024 {
                if let Some(file) = &mut file { let _ = file.write_all(&bytes[..count]); }
                written += count as u64;
            }
            // Keep draining after the bounded log is full; logs cannot block Core.
        }
    });
    Ok(Process { child, job, incoming, writer })
}
fn publish_status(projection: &RwLock<Projection>, sink: &EventSink, phase: &str, reason: &str, restart_count: u32) {
    let status = { let mut p = projection.write().unwrap(); p.status.phase = phase.into(); p.status.reason = reason.into(); p.status.restart_count = restart_count; p.status.clone() };
    sink("host://status", serde_json::to_value(status).unwrap());
}
fn active(snapshot: &Value) -> bool { matches!(snapshot["start_operation"]["status"].as_str(), Some("accepted" | "preparing" | "cancelling")) || matches!(snapshot["lifecycle"].as_str(), Some("starting" | "recording" | "stopping" | "saving")) }
pub fn needs_close_confirmation(snapshot: &Value) -> bool {
    active(snapshot) || pending_background_jobs(snapshot)
}
pub fn pending_background_jobs(snapshot: &Value) -> bool {
    ["export_jobs","archive_jobs","maintenance_jobs"].iter().any(|field| snapshot[*field].as_array().is_some_and(|jobs| jobs.iter().any(|job| {
        let status = job["status"].as_str().or_else(|| job["state"].as_str()).unwrap_or("");
        !matches!(status, ""|"succeeded"|"failed"|"cancelled"|"abandoned"|"interrupted")
    })))
}

fn supervise(config: LaunchConfig, requests: Receiver<Request>, projection: Arc<RwLock<Projection>>, wake: Arc<WakeSignal>, sink: EventSink) {
    let mut restart_count = 0u32;
    let mut recent_restarts = VecDeque::new();
    let mut exit_requested = false;
    loop {
        publish_status(&projection, &sink, if restart_count == 0 {"starting"} else {"recovering"}, "正在启动 Core 并检查已提交记录", restart_count);
        let mut process = match launch(&config, wake.clone()) {
            Ok(process) => process,
            Err(error) => {
                publish_status(&projection, &sink, "unavailable", &error, restart_count);
                loop { match requests.recv() {
                    Ok(Request::Restart) => break,
                    Ok(Request::Exit) => { sink("host://exit-ready", json!({"saved":false,"core_unavailable":true})); return; },
                    Ok(Request::Command(_, reply)) => { let _ = reply.send(Err(error.clone())); },
                    Ok(Request::Power(_)) => {},
                    Err(_) => return,
                }}
                continue;
            }
        };
        { projection.write().unwrap().status.adb_server_job_verified = config.adb.is_some(); }
        let now = elapsed_ms();
        let mut watchdog = Watchdog::new(now);
        let mut heartbeat_sent = now.saturating_sub(HEARTBEAT_MS);
        let mut heartbeat_ids = VecDeque::new();
        let mut pending: HashMap<String, (Reply, u64)> = HashMap::new();
        let mut last_loop = now;
        let mut ready = false;
        let mut fault_started = false;
        let mut exit_started = if exit_requested { Some(now) } else { None };
        let mut exit_deadline = if exit_requested { Some(now + 20_000) } else { None };
        let mut waiting_exports = false;
        let mut shutdown_pending = false;
        let mut shutdown_command_id: Option<String> = None;
        let mut last_shutdown_attempt = 0;
        let mut forwarder = DisplayForwarder::new(now);
        let failure = 'running: loop {
            let wake_epoch = wake.snapshot();
            let now = elapsed_ms();
            if now.saturating_sub(last_loop) > 2_000 {
                watchdog.resumed(now);
                if ready { let snapshot = projection.read().unwrap().snapshot.clone(); let _ = process.writer.try_send(internal_command(&snapshot, "host_resume", format!("host-resume-{}", unique_id()))); }
            }
            last_loop = now;
            for _ in 0..INCOMING_CAPACITY {
                let (message, received_ms) = match process.incoming.try_recv() {
                    Ok(Ok(item)) => item,
                    Ok(Err(error)) => break 'running format!("Core 通道已关闭：{error}"),
                    Err(TryRecvError::Empty) => break,
                    Err(TryRecvError::Disconnected) => break 'running "Core 通道已关闭".into(),
                };
                let kind = message["type"].as_str().unwrap_or("");
                if kind == "hello" {
                    if message["component_contract"].as_str() != Some("perfcat-start-operation-v5") { break 'running "桌面宿主与 Core 版本不一致，请修复完整程序目录".into(); }
                    if ready || message["core_instance_id"].as_str().is_none() || !message["snapshot"].is_object() || message["snapshot"]["core_instance_id"] != message["core_instance_id"] { break 'running "Core 握手不合法".into(); }
                    { let mut p = projection.write().unwrap(); p.status.core_instance_id = message["core_instance_id"].as_str().map(str::to_owned); p.snapshot = message["snapshot"].clone(); p.recent_timings.clear(); }
                    ready = true;
                    watchdog.response(now);
                    publish_status(&projection, &sink, "ready", "采集核心已连接", restart_count);
                    let hello_event = snapshot_event(&message["snapshot"]);
                    record_display_timing(&projection, &hello_event, received_ms, elapsed_ms(), "hello", None);
                    sink("core://event", hello_event);
                    continue;
                }
                let expected_instance = projection.read().unwrap().status.core_instance_id.clone();
                if message["core_instance_id"].as_str() != expected_instance.as_deref() { break 'running "Core 实例标识不匹配，已停止桥接旧数据".into(); }
                let old_snapshot = projection.read().unwrap().snapshot.clone();
                if message["snapshot"].is_object() { projection.write().unwrap().snapshot = message["snapshot"].clone(); }
                match kind {
                    "response" => {
                        let id = message["command_id"].as_str().unwrap_or("");
                        if let Some(index) = heartbeat_ids.iter().position(|expected| expected == id) {
                            heartbeat_ids.remove(index);
                            if message["ok"] == true { watchdog.response(now); }
                        }
                        if shutdown_command_id.as_deref() == Some(id) {
                            shutdown_pending = false;
                            shutdown_command_id = None;
                            if message["ok"] == true && exit_started.is_some() { sink("host://exit-ready", json!({"shutdown_confirmed":true})); return; }
                        }
                        if let Some((reply, _)) = pending.remove(id) { let _ = reply.send(Ok(message.clone())); }
                        if message["snapshot"].is_object() {
                            forwarder.submit(snapshot_event(&message["snapshot"]), &old_snapshot, received_ms, "response", Some(id.to_owned()), &projection, &sink);
                        }
                    }
                    "event" => {
                        // Control/lifecycle events are emitted immediately. Equivalent display
                        // projections may be coalesced, never their persisted raw data.
                        forwarder.submit(message, &old_snapshot, received_ms, "event", None, &projection, &sink);
                    }
                    _ => break 'running "Core 返回未知协议消息".into(),
                }
            }
            forwarder.flush_due(elapsed_ms(), &projection, &sink);
            for _ in 0..COMMAND_CAPACITY {
                match requests.try_recv() {
                    Ok(Request::Command(command, reply)) => {
                        let allowed_during_exit = matches!(command["name"].as_str(),Some("subscribe_snapshot"|"get_export"|"get_archive"|"cancel_export"|"cancel_archive"|"stop"|"cancel_start"));
                        if !ready || fault_started || (exit_started.is_some() && !allowed_during_exit) { let _ = reply.send(Err("Core 正在连接或结束，请等待状态确认".into())); continue; }
                        let id = command["command_id"].as_str().unwrap().to_owned();
                        if pending.len() >= COMMAND_CAPACITY || pending.contains_key(&id) { let _ = reply.send(Err("命令正在处理，请等待原操作结果".into())); continue; }
                        match process.writer.try_send(command) {
                            Ok(()) => { pending.insert(id, (reply, now)); },
                            Err(_) => { let _ = reply.send(Err("Core 写队列繁忙".into())); },
                        }
                    }
                    Ok(Request::Power(resumed)) => {
                        if resumed { watchdog.resumed(now); }
                        if ready { let snapshot = projection.read().unwrap().snapshot.clone(); let _ = process.writer.try_send(internal_command(&snapshot, if resumed {"host_resume"} else {"host_suspend"}, format!("host-power-{}", unique_id()))); }
                    }
                    Ok(Request::Exit) => {
                        exit_requested = true;
                        if exit_started.is_none() {
                            exit_started = Some(now);
                            exit_deadline = Some(now + 20_000);
                            let snapshot = projection.read().unwrap().snapshot.clone();
                            publish_status(&projection, &sink, "stopping", "正在结束并保存，完成后退出", restart_count);
                            if active(&snapshot) { let _ = process.writer.try_send(internal_command(&snapshot, "stop", format!("host-stop-{}", unique_id()))); }
                        }
                    }
                    Ok(Request::Restart) => {
                        if active(&projection.read().unwrap().snapshot) { sink("host://error", json!({"message":"测试活动期间不能手动重启核心，请先结束并保存"})); }
                        else { break 'running "用户请求重启 Core".into(); }
                    }
                    Err(TryRecvError::Empty) => break,
                    Err(TryRecvError::Disconnected) => return,
                }
            }
            let expired: Vec<_> = pending.iter().filter(|(_, (_, started))| now.saturating_sub(*started) >= COMMAND_TIMEOUT_MS).map(|(id, _)| id.clone()).collect();
            for id in expired { if let Some((reply, _)) = pending.remove(&id) { let _ = reply.send(Err("Core 命令超时，请重新同步状态".into())); } }
            if ready && now.saturating_sub(heartbeat_sent) >= HEARTBEAT_MS {
                let id = format!("host-heartbeat-{}", unique_id());
                let snapshot = projection.read().unwrap().snapshot.clone();
                if process.writer.try_send(internal_command(&snapshot, "heartbeat", id.clone())).is_ok() {
                    heartbeat_ids.push_back(id);
                    while heartbeat_ids.len() > 8 { heartbeat_ids.pop_front(); }
                }
                heartbeat_sent = now;
            }
            if exit_started.is_some() {
                let snapshot = projection.read().unwrap().snapshot.clone();
                let exporting = pending_background_jobs(&snapshot);
                if !active(&snapshot) && exporting {
                    exit_deadline = None; // The user explicitly chose to wait for exports.
                    if !waiting_exports { publish_status(&projection, &sink, "stopping", "测试已结束，正在等待导出、导入或记录维护完成后退出", restart_count); waiting_exports = true; }
                }
                if ready && !active(&snapshot) && !exporting && !shutdown_pending && now.saturating_sub(last_shutdown_attempt) >= 250 {
                    if exit_deadline.is_none() { exit_deadline = Some(now + 20_000); }
                    let id = format!("host-shutdown-{}", unique_id());
                    shutdown_pending = process.writer.try_send(internal_command(&snapshot, "shutdown", id.clone())).is_ok();
                    if shutdown_pending { shutdown_command_id = Some(id); }
                    last_shutdown_attempt = now;
                }
                if exit_deadline.is_some_and(|deadline| now >= deadline) {
                    exit_started = None;
                    exit_requested = false;
                    exit_deadline = None;
                    waiting_exports = false;
                    publish_status(&projection, &sink, "ready", "退出保存未完成，请查看可恢复记录", restart_count);
                    sink("host://exit-failed", json!({"message":"保存未在 20 秒内完成，保留窗口供恢复操作；尚未宣称保存成功","snapshot":snapshot}));
                }
            }
            match watchdog.check(now) {
                WatchdogDecision::Healthy => {},
                WatchdogDecision::GracefulExit if !fault_started => {
                    fault_started = true;
                    publish_status(&projection, &sink, "unresponsive", "Core 无响应，正在尝试有界退出；已保存范围以恢复结果为准", restart_count);
                    let snapshot = projection.read().unwrap().snapshot.clone();
                    if ready { let _ = process.writer.try_send(internal_command(&snapshot, if active(&snapshot) {"stop"} else {"shutdown"}, format!("host-fault-exit-{}", unique_id()))); }
                },
                WatchdogDecision::GracefulExit => {
                    let snapshot = projection.read().unwrap().snapshot.clone();
                    if ready && !active(&snapshot) && !shutdown_pending {
                        let id = format!("host-shutdown-{}", unique_id());
                        shutdown_pending = process.writer.try_send(internal_command(&snapshot, "shutdown", id.clone())).is_ok();
                        if shutdown_pending { shutdown_command_id = Some(id); }
                    }
                },
                WatchdogDecision::Terminate => break 'running "Core 心跳超时，已结束私有进程并准备恢复已提交记录".into(),
            }
            match process.child.try_wait() { Ok(Some(status)) => break 'running format!("Core 已退出：{status}"), Err(error) => break 'running format!("Core 状态查询失败：{error}"), Ok(None) => {} }
            let after = elapsed_ms();
            let mut wait_ms = 50u64;
            if let Some(coalesce_wait) = forwarder.next_wait_ms(after) {
                wait_ms = wait_ms.min(coalesce_wait);
            }
            if ready {
                wait_ms = wait_ms.min(heartbeat_sent.saturating_add(HEARTBEAT_MS).saturating_sub(after));
            }
            for (_, (_, started)) in &pending {
                wait_ms = wait_ms.min(started.saturating_add(COMMAND_TIMEOUT_MS).saturating_sub(after));
            }
            if let Some(deadline) = exit_deadline {
                wait_ms = wait_ms.min(deadline.saturating_sub(after));
            }
            wake.wait_timeout_or_change(wake_epoch, Duration::from_millis(wait_ms));
        };
        sink("host://core-failure",json!({"reason":failure,"core_instance_id":projection.read().unwrap().status.core_instance_id,"restart_count":restart_count}));
        for (_, (reply, _)) in pending.drain() { let _ = reply.send(Err(failure.clone())); }
        drop(process); // owns and terminates ONLY this private Job, never shared adb server
        reset_projection_state(&projection);
        restart_count += 1;
        let now = elapsed_ms();
        recent_restarts.push_back(now);
        while recent_restarts.front().is_some_and(|time| now.saturating_sub(*time) > 60_000) { recent_restarts.pop_front(); }
        if recent_restarts.len() >= 3 {
            publish_status(&projection, &sink, "unavailable", &format!("Core 连续中断：{failure}。请修复安装后重试"), restart_count);
            loop { match requests.recv() {
                Ok(Request::Restart) => { recent_restarts.clear(); break; },
                Ok(Request::Exit) => { sink("host://exit-ready", json!({"saved":false,"recovery_required":true})); return; },
                Ok(Request::Command(_, reply)) => { let _ = reply.send(Err("Core 当前不可用，请重启核心或修复安装".into())); },
                Ok(Request::Power(_)) => {},
                Err(_) => return,
            }}
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn same_revision_coalesces_until_control_changes() {
        let mut pending = None;
        let previous = json!({"control_revision":"3"});
        for seq in 10..=14 {
            assert!(display_event(json!({"event_name":"snapshot","control_revision":"3","event_sequence":seq}), &previous, &mut pending).is_none());
        }
        assert_eq!(pending.as_ref().unwrap()["event_sequence"], 14);
        assert_eq!(pending.as_ref().unwrap()["coalesced"], true);
        assert!(display_event(json!({"event_name":"snapshot","control_revision":"4"}), &previous, &mut pending).is_some());
        assert!(pending.is_none());
        let diagnostic = json!({"event_name":"diagnostic","control_revision":"3"});
        assert_eq!(display_event(diagnostic.clone(), &previous, &mut pending), Some(diagnostic));
        assert!(pending.is_none());
    }
    #[test]
    fn sessionless_start_operation_blocks_restart_and_uses_stop_on_exit() {
        for status in ["accepted", "preparing", "cancelling"] {
            let snapshot = json!({"lifecycle":"ended", "session":null, "start_operation":{"status":status}});
            assert!(active(&snapshot));
            assert!(needs_close_confirmation(&snapshot));
            assert!(needs_close_confirmation(&json!({"lifecycle":"idle","start_operation":{"status":status}})));
            assert!(internal_command(&snapshot,"stop","host-stop".into())["session_id"].is_null());
        }
        assert!(!needs_close_confirmation(&json!({"lifecycle":"idle"})));
        assert!(needs_close_confirmation(&json!({"lifecycle":"saving"})));
        assert!(needs_close_confirmation(&json!({"export_jobs":[{"status":"generating"}]})));
        assert!(!active(&json!({"lifecycle":"idle","session":null,"start_operation":{"status":"cancelled"}})));
    }
    #[test]
    fn heartbeat_has_five_plus_five_second_bounded_failure() {
        let mut watch = Watchdog::new(0);
        assert_eq!(watch.check(4999), WatchdogDecision::Healthy);
        assert_eq!(watch.check(5000), WatchdogDecision::GracefulExit);
        assert_eq!(watch.check(9999), WatchdogDecision::GracefulExit);
        assert_eq!(watch.check(10000), WatchdogDecision::Terminate);
    }
    #[test]
    fn late_response_cannot_cancel_termination_barrier() {
        let mut watch = Watchdog::new(100);
        assert_eq!(watch.check(5100), WatchdogDecision::GracefulExit);
        watch.response(5200);
        watch.resumed(5400);
        assert_eq!(watch.check(10100), WatchdogDecision::Terminate);
    }
    #[test]
    fn resume_starts_fresh_grace_and_clock_rollback_is_saturating() {
        let mut watch = Watchdog::new(100);
        watch.resumed(8 * 60 * 60 * 1000);
        assert_eq!(watch.check(8 * 60 * 60 * 1000 + 4999), WatchdogDecision::Healthy);
        assert_eq!(watch.check(50), WatchdogDecision::Healthy);
    }
    #[test]
    fn heartbeat_preserves_decimal_ids_and_current_core_instance() {
        let snapshot = json!({"core_instance_id":"new","control_revision":"18446744073709551615","target_generation":"4","session":{"id":"s"}});
        let command = internal_command(&snapshot, "heartbeat", "hb".into());
        assert_eq!(command["expected_control_revision"], "18446744073709551615");
        assert_eq!(command["core_instance_id"], "new");
        assert!(validate_command(&command).is_ok());
    }
    #[test]
    fn export_wait_uses_core_status_and_terminal_failures_do_not_block_exit() {
        assert!(pending_background_jobs(&json!({"export_jobs":[{"status":"generating"}]})));
        assert!(pending_background_jobs(&json!({"export_jobs":[{"status":"waiting_resources"}]})));
        assert!(!pending_background_jobs(&json!({"export_jobs":[{"status":"failed"},{"status":"cancelled"},{"status":"succeeded"}]})));
    }
    #[test]
    fn archive_publication_and_committed_maintenance_keep_exit_waiting() {
        assert!(pending_background_jobs(&json!({"archive_jobs":[{"status":"published_pending_catalog"}]})));
        assert!(pending_background_jobs(&json!({"archive_jobs":[{"status":"cancelling"}]})));
        assert!(pending_background_jobs(&json!({"maintenance_jobs":[{"status":"queued_recovery"}]})));
        assert!(pending_background_jobs(&json!({"maintenance_jobs":[{"status":"running"}]})));
        assert!(!pending_background_jobs(&json!({"archive_jobs":[{"status":"succeeded"}],"maintenance_jobs":[{"status":"failed"}]})));
    }
    #[test]
    fn host_projection_includes_every_schema_event_field() {
        let schema:Value=serde_json::from_str(include_str!("../../protocol/protocol.schema.json")).unwrap();
        let event=snapshot_event(&json!({"core_instance_id":"c","control_revision":"12","event_sequence":"24","session":{"id":"s"}}));
        for field in schema["$defs"]["event"]["required"].as_array().unwrap() {
            assert!(event.get(field.as_str().unwrap()).is_some(),"missing event field {field}");
        }
        assert_eq!(event["session_id"],"s");
        assert_eq!(event["control_revision"],"12");
    }
    #[test]
    fn wake_signal_handles_notify_before_wait_coalescing_and_silent_timeout() {
        let wake = Arc::new(WakeSignal::new());
        let s0 = wake.snapshot();
        wake.notify();
        let before = elapsed_ms();
        assert!(wake.wait_timeout_or_change(s0, Duration::from_secs(2)));
        assert!(elapsed_ms().saturating_sub(before) < 200);
        let s1 = wake.snapshot();
        for _ in 0..8 { wake.notify(); }
        assert_eq!(wake.snapshot(), s1 + 8);
        assert!(wake.wait_timeout_or_change(s1, Duration::from_secs(2)));
        let s2 = wake.snapshot();
        let wait_start = elapsed_ms();
        assert!(!wake.wait_timeout_or_change(s2, Duration::from_millis(25)));
        assert!(elapsed_ms().saturating_sub(wait_start) >= 15);
        let wake2 = wake.clone();
        let s3 = wake.snapshot();
        let handle = thread::spawn(move || {
            thread::sleep(Duration::from_millis(5));
            wake2.notify();
        });
        assert!(wake.wait_timeout_or_change(s3, Duration::from_secs(2)));
        handle.join().unwrap();
    }
    #[test]
    fn display_forward_timing_separates_immediate_control_and_coalesced_snapshots() {
        let projection = Arc::new(RwLock::new(Projection::default()));
        let emitted = Arc::new(Mutex::new(Vec::<Value>::new()));
        let sink_out = emitted.clone();
        let sink: EventSink = Arc::new(move |channel, value| {
            assert_eq!(channel, "core://event");
            sink_out.lock().unwrap().push(value);
        });
        let start = elapsed_ms();
        let mut forwarder = DisplayForwarder::new(start);
        let previous = json!({"control_revision":"3"});
        // 1) Control-revision change with real queued delay before forwarding passes through immediately
        //    and measures actual non-zero queueing delta between receive and sink delivery.
        let recv_ctrl = elapsed_ms();
        thread::sleep(Duration::from_millis(25));
        let ctrl_timing = forwarder.submit(
            json!({"core_instance_id":"core-1","event_name":"snapshot","control_revision":"4","event_sequence":"100"}),
            &previous,
            recv_ctrl,
            "event",
            None,
            &projection,
            &sink,
        ).expect("control revision change must bypass coalescing");
        assert!(!ctrl_timing.coalesced);
        assert_eq!(ctrl_timing.core_instance_id, "core-1");
        assert_eq!(ctrl_timing.source_kind, "event");
        assert_eq!(ctrl_timing.command_id, None);
        assert_eq!(ctrl_timing.event_sequence, "100");
        assert!(ctrl_timing.rust_emitted_ms >= ctrl_timing.rust_received_ms + 15);
        assert_eq!(emitted.lock().unwrap().len(), 1);
        // 1b) A response snapshot reusing the same event_sequence ("100") on the same Core instance
        //     must be distinguished by source_kind + command_id without colliding with the event timing.
        let recv_resp = elapsed_ms();
        let resp_timing = forwarder.submit(
            json!({"core_instance_id":"core-1","event_name":"snapshot","control_revision":"5","event_sequence":"100"}),
            &json!({"control_revision":"4"}),
            recv_resp,
            "response",
            Some("cmd-start-1".into()),
            &projection,
            &sink,
        ).expect("response control revision change must forward immediately");
        assert_eq!(resp_timing.source_kind, "response");
        assert_eq!(resp_timing.command_id.as_deref(), Some("cmd-start-1"));
        assert_eq!(resp_timing.event_sequence, "100");
        // 2) Ordinary same-revision snapshots coalesce until 100 ms boundary.
        let same_prev = json!({"control_revision":"5"});
        let recv_a = elapsed_ms();
        assert!(forwarder.submit(json!({"core_instance_id":"core-1","event_name":"snapshot","control_revision":"5","event_sequence":"101"}), &same_prev, recv_a, "event", None, &projection, &sink).is_none());
        let recv_b = elapsed_ms();
        assert!(forwarder.submit(json!({"core_instance_id":"core-1","event_name":"snapshot","control_revision":"5","event_sequence":"102"}), &same_prev, recv_b, "event", None, &projection, &sink).is_none());
        assert!(forwarder.has_pending());
        assert_eq!(emitted.lock().unwrap().len(), 2);
        while elapsed_ms().saturating_sub(start) < 115 { thread::sleep(Duration::from_millis(10)); }
        let coalesced_timing = forwarder.flush_due(elapsed_ms(), &projection, &sink).expect("coalesced snapshot must flush after 100ms");
        assert!(coalesced_timing.coalesced);
        assert_eq!(coalesced_timing.event_sequence, "102");
        assert!(coalesced_timing.rust_emitted_ms >= coalesced_timing.rust_received_ms + 50);
        assert_eq!(emitted.lock().unwrap().len(), 3);
        // 3) Unique correlation lookup separates event vs response with same event_sequence,
        //    and returns None when core_instance_id, source_kind, or command_id does not match.
        {
            let guard = projection.read().unwrap();
            let ev_hit = lookup_display_timing(&guard, "core-1", "event", "100", None).unwrap();
            assert_eq!(ev_hit.control_revision, "4");
            let resp_hit = lookup_display_timing(&guard, "core-1", "response", "100", Some("cmd-start-1")).unwrap();
            assert_eq!(resp_hit.control_revision, "5");
            assert!(lookup_display_timing(&guard, "core-1", "response", "100", Some("cmd-other")).is_none());
            assert!(lookup_display_timing(&guard, "core-1", "response", "100", None).is_none());
            assert!(lookup_display_timing(&guard, "core-2", "event", "100", None).is_none());
            assert!(lookup_display_timing(&guard, "core-1", "event", "102", None).unwrap().coalesced);
        }
        // 4) Core restart resets projection + clears old timings so restarted sequence "100" never collides.
        reset_projection_state(&projection);
        assert!(projection.read().unwrap().recent_timings.is_empty());
        assert!(lookup_display_timing(&projection.read().unwrap(), "core-1", "event", "100", None).is_none());
        let recv_new = elapsed_ms();
        let new_core_timing = forwarder.submit(
            json!({"core_instance_id":"core-2","event_name":"snapshot","control_revision":"1","event_sequence":"100"}),
            &json!({}),
            recv_new,
            "event",
            None,
            &projection,
            &sink,
        ).expect("new core snapshot must forward immediately");
        assert_eq!(new_core_timing.core_instance_id, "core-2");
        let guard = projection.read().unwrap();
        assert!(lookup_display_timing(&guard, "core-1", "event", "100", None).is_none());
        assert_eq!(lookup_display_timing(&guard, "core-2", "event", "100", None).unwrap().control_revision, "1");
    }
}
