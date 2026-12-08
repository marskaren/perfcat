use std::{io, process::{Child, Command}};

#[cfg(windows)]
mod platform {
    use super::*;
    use std::{mem::{size_of, zeroed}, os::windows::{io::AsRawHandle, process::CommandExt}, ptr::null};
    use windows_sys::Win32::{
        Foundation::{CloseHandle, SetHandleInformation, HANDLE, HANDLE_FLAG_INHERIT, INVALID_HANDLE_VALUE},
        System::{
            Diagnostics::ToolHelp::{CreateToolhelp32Snapshot, Thread32First, Thread32Next, THREADENTRY32, TH32CS_SNAPTHREAD, Process32FirstW, Process32NextW, PROCESSENTRY32W, TH32CS_SNAPPROCESS},
            JobObjects::{AssignProcessToJobObject, CreateJobObjectW, IsProcessInJob, SetInformationJobObject, TerminateJobObject, JobObjectExtendedLimitInformation, JOBOBJECT_EXTENDED_LIMIT_INFORMATION, JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE},
            Threading::{OpenThread, ResumeThread, OpenProcess, PROCESS_QUERY_LIMITED_INFORMATION, THREAD_SUSPEND_RESUME, CREATE_NO_WINDOW, CREATE_SUSPENDED},
        },
    };

    pub struct PrivateJob(HANDLE);
    impl PrivateJob {
        pub fn new() -> io::Result<Self> {
            unsafe {
                let handle = CreateJobObjectW(null(), null());
                if handle.is_null() { return Err(io::Error::last_os_error()); }
                let job = Self(handle);
                if SetHandleInformation(handle, HANDLE_FLAG_INHERIT, 0) == 0 { return Err(io::Error::last_os_error()); }
                let mut info: JOBOBJECT_EXTENDED_LIMIT_INFORMATION = zeroed();
                info.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
                if SetInformationJobObject(handle, JobObjectExtendedLimitInformation, &info as *const _ as _, size_of::<JOBOBJECT_EXTENDED_LIMIT_INFORMATION>() as u32) == 0 {
                    return Err(io::Error::last_os_error());
                }
                Ok(job)
            }
        }

        /// Suspended creation closes the spawn-to-job assignment race. The child cannot
        /// launch a device client until it belongs to this non-inheritable private job.
        pub fn spawn(&self, command: &mut Command) -> io::Result<Child> {
            command.creation_flags(CREATE_SUSPENDED | CREATE_NO_WINDOW);
            let mut child = command.spawn()?;
            let result = unsafe {
                if AssignProcessToJobObject(self.0, child.as_raw_handle() as HANDLE) == 0 {
                    Err(io::Error::last_os_error())
                } else {
                    resume_primary_thread(child.id())
                }
            };
            if let Err(error) = result { let _ = child.kill(); let _ = child.wait(); return Err(error); }
            Ok(child)
        }
        pub fn terminate(&self) { unsafe { TerminateJobObject(self.0, 1); } }

        pub fn verify_adb_server_excluded(&self) -> io::Result<usize> {
            unsafe {
                let snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
                if snapshot == INVALID_HANDLE_VALUE { return Err(io::Error::last_os_error()); }
                let mut entry: PROCESSENTRY32W = zeroed();
                entry.dwSize = size_of::<PROCESSENTRY32W>() as u32;
                let mut current = Process32FirstW(snapshot, &mut entry);
                let mut count = 0;
                let mut failure = None;
                while current != 0 {
                    let end = entry.szExeFile.iter().position(|&c| c == 0).unwrap_or(entry.szExeFile.len());
                    if String::from_utf16_lossy(&entry.szExeFile[..end]).eq_ignore_ascii_case("adb.exe") {
                        let process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, 0, entry.th32ProcessID);
                        if !process.is_null() {
                            let mut belongs = 0;
                            let ok = IsProcessInJob(process, self.0, &mut belongs);
                            CloseHandle(process);
                            if ok == 0 { failure = Some(io::Error::last_os_error()); break; }
                            if belongs != 0 { failure = Some(io::Error::other("共享 ADB server 意外进入私有 Job")); break; }
                            count += 1;
                        }
                    }
                    current = Process32NextW(snapshot, &mut entry);
                }
                CloseHandle(snapshot);
                if let Some(error) = failure { Err(error) } else { Ok(count) }
            }
        }
    }
    impl Drop for PrivateJob { fn drop(&mut self) { unsafe { CloseHandle(self.0); } } }
    unsafe fn resume_primary_thread(process_id: u32) -> io::Result<()> {
        let snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
        if snapshot == INVALID_HANDLE_VALUE { return Err(io::Error::last_os_error()); }
        let mut entry: THREADENTRY32 = zeroed();
        entry.dwSize = size_of::<THREADENTRY32>() as u32;
        let mut current = Thread32First(snapshot, &mut entry);
        let mut result = Err(io::Error::new(io::ErrorKind::NotFound, "Core 主线程不存在"));
        while current != 0 {
            if entry.th32OwnerProcessID == process_id {
                let thread = OpenThread(THREAD_SUSPEND_RESUME, 0, entry.th32ThreadID);
                if !thread.is_null() {
                    result = if ResumeThread(thread) == u32::MAX { Err(io::Error::last_os_error()) } else { Ok(()) };
                    CloseHandle(thread);
                } else { result = Err(io::Error::last_os_error()); }
                break;
            }
            current = Thread32Next(snapshot, &mut entry);
        }
        CloseHandle(snapshot);
        result
    }
    pub fn hide_console(command: &mut Command) { command.creation_flags(CREATE_NO_WINDOW); }
    pub fn elapsed_ms() -> u64 { unsafe { windows_sys::Win32::System::SystemInformation::GetTickCount64() } }
}

#[cfg(not(windows))]
mod platform {
    use super::*;
    use std::sync::OnceLock;
    pub struct PrivateJob;
    impl PrivateJob {
        pub fn new() -> io::Result<Self> { Ok(Self) }
        pub fn spawn(&self, command: &mut Command) -> io::Result<Child> { command.spawn() }
        pub fn terminate(&self) {}
        pub fn verify_adb_server_excluded(&self) -> io::Result<usize> { Ok(0) }
    }
    pub fn hide_console(_: &mut Command) {}
    pub fn elapsed_ms() -> u64 {
        static EPOCH: OnceLock<std::time::Instant> = OnceLock::new();
        EPOCH.get_or_init(std::time::Instant::now).elapsed().as_millis() as u64
    }
}
pub use platform::*;
