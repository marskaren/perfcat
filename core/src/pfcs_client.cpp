#include "perfcat/pfcs_client.hpp"
#include <algorithm>
#include <cstring>
#include <set>

namespace perfcat {
namespace {
void require_proto(bool ok, const char* msg) {
 if (!ok) throw Error("helper_protocol", msg);
}
} // namespace

std::vector<uint8_t> pfcs_encode_frame(uint16_t kind, uint32_t request_id, uint32_t worker_gen,
                                       uint32_t flags, const std::vector<uint8_t>& payload) {
 require_proto(payload.size() <= PFCS_MAX_PAYLOAD, "PFCS 帧载荷超出 4 MiB 上限");
 std::vector<uint8_t> out(PFCS_HEADER_SIZE + payload.size());
 pfcs_header_t h{PFCS_VERSION, kind, request_id, worker_gen, flags, static_cast<uint32_t>(payload.size())};
 pfcs_encode_header(out.data(), &h);
 if (!payload.empty()) std::memcpy(out.data() + PFCS_HEADER_SIZE, payload.data(), payload.size());
 return out;
}

std::vector<uint8_t> pfcs_encode_lease(const std::string& session) {
 require_proto(!session.empty() && session.size() <= PFCS_MAX_SESSION_LEN, "PFCS 租约会话标识无效");
 std::vector<uint8_t> payload(session.begin(), session.end());
 return pfcs_encode_frame(PFCS_KIND_LEASE, 0, 0, 0, payload);
}

std::vector<uint8_t> pfcs_encode_stop(const std::string& session, uint32_t drain_budget_ms) {
 require_proto(!session.empty() && session.size() <= PFCS_MAX_SESSION_LEN, "PFCS 停止会话标识无效");
 std::vector<uint8_t> payload(8 + session.size(), 0);
 pfcs_put_u32(payload.data(), drain_budget_ms);
 pfcs_put_u32(payload.data() + 4, 0);
 std::memcpy(payload.data() + 8, session.data(), session.size());
 return pfcs_encode_frame(PFCS_KIND_STOP, 0, 0, 0, payload);
}

std::vector<uint8_t> pfcs_encode_batch_req(uint32_t request_id, uint32_t pid, uint32_t section_mask,
                                           uint32_t deadline_ms, const std::string& latency_layer,
                                           const std::string& window_filter) {
 require_proto(section_mask != 0 && (section_mask & ~PFCS_SEC_ALL_MASK) == 0, "PFCS 批请求段掩码无效");
 require_proto(latency_layer.size() <= PFCS_MAX_LATENCY_LAYER, "PFCS 图层名称超过上限");
 require_proto(window_filter.size() <= PFCS_MAX_WINDOW_FILTER, "PFCS 窗口过滤参数超过上限");
 require_proto(((section_mask & PFCS_SEC_BIT(PFCS_SEC_LATENCY)) == 0) || !latency_layer.empty(),
               "PFCS 帧延迟请求缺少图层名");
 require_proto(window_filter.empty() || ((section_mask & PFCS_SEC_BIT(PFCS_SEC_WINDOWS)) != 0),
               "PFCS 窗口过滤缺少窗口分段");
 for (unsigned char ch : window_filter) {
  require_proto(std::isalnum(ch) || ch == '.' || ch == '_' || ch == '-' || ch == '/', "PFCS 窗口过滤字符无效");
 }
 std::vector<uint8_t> payload(16 + latency_layer.size() + window_filter.size(), 0);
 pfcs_put_u32(payload.data() + 0, pid);
 pfcs_put_u32(payload.data() + 4, section_mask);
 pfcs_put_u32(payload.data() + 8, deadline_ms);
 pfcs_put_u16(payload.data() + 12, static_cast<uint16_t>(latency_layer.size()));
 pfcs_put_u16(payload.data() + 14, static_cast<uint16_t>(window_filter.size()));
 if (!latency_layer.empty()) std::memcpy(payload.data() + 16, latency_layer.data(), latency_layer.size());
 if (!window_filter.empty()) std::memcpy(payload.data() + 16 + latency_layer.size(), window_filter.data(), window_filter.size());
 return pfcs_encode_frame(PFCS_KIND_BATCH_REQ, request_id, 0, 0, payload);
}

std::vector<PfcsFrame> PfcsDecoder::feed(const std::vector<uint8_t>& bytes) {
 constexpr size_t max_buf = size_t(PFCS_HEADER_SIZE) + size_t(PFCS_MAX_PAYLOAD) + 65536u;
 require_proto(bytes.size() <= max_buf && buffer_.size() <= max_buf - bytes.size(), "PFCS 帧流缓存超限");
 buffer_.insert(buffer_.end(), bytes.begin(), bytes.end());
 std::vector<PfcsFrame> out;
 size_t consumed = 0;
 while (buffer_.size() - consumed >= PFCS_HEADER_SIZE) {
  pfcs_header_t h{};
  const int r = pfcs_decode_header(buffer_.data() + consumed, buffer_.size() - consumed, &h);
  require_proto(r >= 0, "PFCS 帧头魔数、版本或长度无效");
  if (r == 0) break;
  const size_t total = size_t(PFCS_HEADER_SIZE) + size_t(h.payload_len);
  if (buffer_.size() - consumed < total) break;
  PfcsFrame f;
  f.kind = h.kind;
  f.request_id = h.request_id;
  f.worker_gen = h.worker_gen;
  f.flags = h.flags;
  if (h.payload_len > 0) {
   const auto* begin = buffer_.data() + consumed + PFCS_HEADER_SIZE;
   f.payload.assign(begin, begin + h.payload_len);
  }
  out.push_back(std::move(f));
  consumed += total;
 }
 if (consumed > 0) buffer_.erase(buffer_.begin(), buffer_.begin() + static_cast<std::ptrdiff_t>(consumed));
 return out;
}

PfcsHello pfcs_decode_hello(const PfcsFrame& frame) {
 require_proto(frame.kind == PFCS_KIND_HELLO, "期望 PFCS HELLO 帧");
 require_proto(frame.payload.size() >= 36u, "PFCS HELLO 载荷截断");
 const auto* p = frame.payload.data();
 const uint16_t slen = pfcs_get_u16(p + 32);
 const uint16_t reserved = pfcs_get_u16(p + 34);
 require_proto(reserved == 0 && size_t(36u) + slen == frame.payload.size(), "PFCS HELLO 长度不匹配");
 PfcsHello h;
 h.boot_ns = pfcs_get_u64(p + 0);
 h.mono_ns = pfcs_get_u64(p + 8);
 h.binder_ready = pfcs_get_u32(p + 16) != 0;
 h.dumpsys_pdeathsig_safe = pfcs_get_u32(p + 20) != 0;
 h.lease_ms = pfcs_get_u32(p + 24);
 h.worker_pid = pfcs_get_u32(p + 28);
 h.worker_gen = frame.worker_gen;
 h.session.assign(reinterpret_cast<const char*>(p + 36), slen);
 return h;
}

PfcsBatchResponse pfcs_decode_batch_resp(const PfcsFrame& frame, uint32_t expected_mask) {
 require_proto(frame.kind == PFCS_KIND_BATCH_RESP, "期望 PFCS BATCH_RESP 帧");
 require_proto(frame.payload.size() >= 48u, "PFCS BATCH_RESP 头截断");
 const auto* p = frame.payload.data();
 const size_t total = frame.payload.size();

 PfcsBatchResponse resp;
 resp.request_id = frame.request_id;
 resp.worker_gen = frame.worker_gen;
 resp.flags = frame.flags;
 resp.boot_before = pfcs_get_u64(p + 0);
 resp.mono_before = pfcs_get_u64(p + 8);
 resp.boot_after = pfcs_get_u64(p + 16);
 resp.mono_after = pfcs_get_u64(p + 24);
 resp.backend_id = pfcs_get_u32(p + 32);
 resp.command_count = pfcs_get_u32(p + 36);
 resp.parallelism = pfcs_get_u32(p + 40);
 const uint32_t sec_count = pfcs_get_u32(p + 44);
 resp.raw_bytes = size_t(PFCS_HEADER_SIZE) + total;

 require_proto(resp.backend_id <= PFCS_BACKEND_MIXED_DUAL, "PFCS 未知后端类型");
 require_proto(sec_count <= PFCS_SEC_MAX, "PFCS 分段数量超限");

 size_t pos = 48u;
 uint32_t seen_mask = 0;
 for (uint32_t i = 0; i < sec_count; ++i) {
  require_proto(total - pos >= 8u, "PFCS 分段头截断");
  const uint16_t sec_id = pfcs_get_u16(p + pos);
  const uint16_t status = pfcs_get_u16(p + pos + 2);
  const uint32_t data_len = pfcs_get_u32(p + pos + 4);
  pos += 8u;

  require_proto(sec_id >= 1 && sec_id <= PFCS_SEC_MAX, "PFCS 未知分段标识");
  require_proto(status <= PFCS_STATUS_MAX, "PFCS 未知分段状态");
  const uint32_t bit = PFCS_SEC_BIT(sec_id);
  require_proto((seen_mask & bit) == 0, "PFCS 分段重复");
  require_proto(data_len <= pfcs_section_cap(sec_id), "PFCS 分段长度超过单段上限");
  require_proto(data_len <= total - pos, "PFCS 分段内容截断");

  PfcsSection sec;
  sec.id = sec_id;
  sec.status = status;
  if (data_len > 0) sec.data.assign(reinterpret_cast<const char*>(p + pos), data_len);
  resp.sections.emplace(sec_id, std::move(sec));
  seen_mask |= bit;
  pos += data_len;
 }
 require_proto(pos == total, "PFCS BATCH_RESP 存在未消费尾字节");
 if (expected_mask != 0) {
  require_proto(seen_mask == expected_mask, "PFCS BATCH_RESP 缺失或包含未请求的分段");
 }
 return resp;
}

PfcsExit pfcs_decode_exit(const PfcsFrame& frame) {
 require_proto(frame.kind == PFCS_KIND_EXIT, "期望 PFCS EXIT 帧");
 require_proto(frame.payload.size() == 16u, "PFCS EXIT 载荷长度无效");
 const auto* p = frame.payload.data();
 PfcsExit e;
 e.boot_ns = pfcs_get_u64(p + 0);
 e.reason = pfcs_get_u32(p + 8);
 e.unreaped_count = pfcs_get_u32(p + 12);
 e.worker_gen = frame.worker_gen;
 e.flags = frame.flags;
 return e;
}

std::string pfcs_backend_name(uint32_t backend_id) {
 switch (backend_id) {
 case PFCS_BACKEND_BINDER_DUAL: return "pfcs_v2_binder";
 case PFCS_BACKEND_DUMPSYS_DUAL: return "pfcs_v2_dumpsys";
 case PFCS_BACKEND_MIXED_DUAL: return "pfcs_v2_mixed";
 default: return "pfcs_v2_local";
 }
}

std::string pfcs_status_name(uint16_t status) {
 switch (status) {
 case PFCS_STATUS_OK: return "ok";
 case PFCS_STATUS_MISSING: return "missing";
 case PFCS_STATUS_PERMISSION_DENIED: return "permission_denied";
 case PFCS_STATUS_TIMEOUT: return "timeout";
 case PFCS_STATUS_OVERFLOW: return "overflow";
 case PFCS_STATUS_BINDER_ERROR: return "binder_error";
 case PFCS_STATUS_FALLBACK_UNAVAILABLE: return "fallback_unavailable";
 default: return "io_error";
 }
}

PfcsFrameStream::PfcsFrameStream(const Adb& adb, const std::string& serial, const std::string& deployed_path,
                                 const std::string& session, uint32_t connect_timeout_ms,
                                 const FrameStop* stop, const std::string& backend_override,
                                 uint32_t lease_renew_interval_ms)
 : session_(session), lease_renew_interval_ns_(uint64_t(std::max<uint32_t>(lease_renew_interval_ms, 50u)) * 1000000ULL) {
 adb.check();
 adb.cost("requests");
 adb.cost("adb_smart_socket_requests");
 adb.cost("pfcs_stream_connects");
 const uint64_t deadline = host_now_ns() + uint64_t(std::max<uint32_t>(connect_timeout_ms, 500u)) * 1000000ULL;
 std::vector<std::string> argv = {deployed_path, "--frame-stream", "--session", session_};
 if (!backend_override.empty()) {
  argv.push_back("--backend");
  argv.push_back(backend_override);
 }
 if (stop && stop->expired(host_now_ns())) {
  throw Error("frame_stop_timeout", "停止排空达到时限，未闭合尾段保留为未知");
 }
 stream_ = std::make_unique<AdbStream>(serial, argv, connect_timeout_ms,
  [flag = cancel_flag_, task = adb.task()] {
   return flag->load(std::memory_order_acquire) || (task && task->cancelled.load(std::memory_order_acquire));
  }, adb.stream_port(), adb.stream_host());

 std::vector<uint8_t> bytes;
 while (host_now_ns() < deadline) {
  adb.check();
  if (stop && stop->expired(host_now_ns())) {
   stream_->terminate();
   throw Error("frame_stop_timeout", "停止排空达到时限，未闭合尾段保留为未知");
  }
  if (stream_->read(bytes, 10)) {
   adb.cost("response_bytes", bytes.size());
   auto frames = decoder_.feed(bytes);
   for (auto& f : frames) pending_frames_.push_back(std::move(f));
  } else if (stream_->exited() && pending_frames_.empty()) {
   if (decoder_.has_buffered_bytes()) throw Error("helper_protocol", "PFCS 帧流在 HELLO 前被截断");
   if (!stream_->error_text().empty()) throw Error("frame_query", stream_->error_text());
   throw Error("helper_protocol", "PFCS 帧流在 HELLO 前意外结束");
  }
  while (!pending_frames_.empty()) {
   auto f = std::move(pending_frames_.front());
   pending_frames_.pop_front();
   if (f.kind == PFCS_KIND_HELLO) {
    hello_ = pfcs_decode_hello(f);
    require_proto(hello_.session == session_, "PFCS HELLO 会话标识不匹配");
    last_worker_gen_ = hello_.worker_gen;
    last_lease_ns_ = host_now_ns();
    closed_ = false;
    return;
   }
   throw Error("helper_protocol", "PFCS 首帧不是 HELLO");
  }
 }
 stream_->terminate();
 throw Error("frame_query_timeout", "等待 PFCS HELLO 超时");
}

PfcsFrameStream::~PfcsFrameStream() {
 close(150);
}

void PfcsFrameStream::maybe_renew_lease(const Adb& adb) {
 if (!alive()) return;
 const uint64_t now = host_now_ns();
 if (now >= last_lease_ns_ && now - last_lease_ns_ < lease_renew_interval_ns_) return;
 auto wire = pfcs_encode_lease(session_);
 if (!stream_->write(wire)) {
  closed_ = true;
  stream_->terminate();
  return;
 }
 last_lease_ns_ = now;
 adb.cost("pfcs_leases_sent");
}

PfcsBatchResponse PfcsFrameStream::request_batch(const Adb& adb, uint32_t pid, uint32_t section_mask,
                                                 const std::string& latency_layer, uint32_t deadline_ms,
                                                 const FrameStop* stop, const std::string& window_filter) {
 adb.check();
 if (!alive()) throw Error("frame_query", "PFCS 帧流连接已关闭");
 if (stop && stop->expired(host_now_ns())) throw Error("frame_stop_timeout", "停止排空达到时限，未闭合尾段保留为未知");

 maybe_renew_lease(adb);
 if (!alive()) throw Error("frame_query", "PFCS 帧流续租失败");

 const uint32_t req_id = ++next_request_id_;
 const uint32_t clamped_ms = std::clamp<uint32_t>(deadline_ms ? deadline_ms : PFCS_DEFAULT_DEADLINE_MS,
                                                  PFCS_MIN_DEADLINE_MS, PFCS_MAX_DEADLINE_MS);
 auto req_wire = pfcs_encode_batch_req(req_id, pid, section_mask, clamped_ms, latency_layer, window_filter);
 if (!stream_->write(req_wire)) {
  closed_ = true;
  throw Error("frame_query", "发送 PFCS 批请求失败");
 }
 adb.cost("pfcs_batch_requests");

 // Give the host wait budget slight slack beyond the device-side deadline so the
 // device can deliver its own partial-timeout BATCH_RESP cleanly before host aborts.
 uint64_t wait_deadline = host_now_ns() + uint64_t(clamped_ms + 300u) * 1000000ULL;
 bool stop_budget_sent = false;
 std::vector<uint8_t> bytes;
 while (host_now_ns() < wait_deadline) {
  adb.check();
  if (stop) {
   const uint64_t now = host_now_ns();
   if (stop->expired(now)) {
    close(50);
    throw Error("frame_stop_timeout", "停止排空达到时限，未闭合尾段保留为未知");
   }
   const uint64_t cut = stop->cutoff.load();
   if (cut && !stop_budget_sent && cut + frame_stop_budget_ns < wait_deadline) {
    stop_budget_sent = true;
    stop_sent_ = true;
    const uint64_t stop_end = cut + frame_stop_budget_ns;
    wait_deadline = stop_end;
    const uint32_t rem_ms = now < stop_end ? static_cast<uint32_t>(std::min<uint64_t>(PFCS_MAX_DEADLINE_MS, (stop_end - now) / 1000000ULL)) : 0u;
    (void)stream_->write(pfcs_encode_stop(session_, rem_ms));
   }
  }
  if (pending_frames_.empty()) {
   if (stream_->read(bytes, 10)) {
    adb.cost("response_bytes", bytes.size());
    try {
     for (auto& f : decoder_.feed(bytes)) pending_frames_.push_back(std::move(f));
    } catch (...) {
     closed_ = true;
     stream_->terminate();
     throw;
    }
   } else if (stream_->exited()) {
    closed_ = true;
    if (decoder_.has_buffered_bytes()) throw Error("helper_protocol", "PFCS 帧流在完整响应前截断");
    throw Error("frame_query", stream_->error_text().empty() ? "PFCS 帧流在等待响应期间断开" : stream_->error_text());
   }
  }
  while (!pending_frames_.empty()) {
   auto f = std::move(pending_frames_.front());
   pending_frames_.pop_front();
   if (f.kind == PFCS_KIND_EXIT) {
    PfcsExit ex{};
    try { ex = pfcs_decode_exit(f); } catch (...) { closed_ = true; stream_->terminate(); throw; }
    last_exit_ = ex;
    closed_ = true;
    stream_->terminate();
    if (ex.unreaped_count > 0 || (ex.flags & PFCS_FLAG_UNREAPED_DESCENDANT)) {
     throw Error("pfcs_worker_unreaped", "设备端帧采集子进程组未能完全收净");
    }
    throw Error("frame_query", "PFCS 帧流提前退出，原因码 " + std::to_string(ex.reason));
   }
   if (f.kind != PFCS_KIND_BATCH_RESP) {
    closed_ = true;
    stream_->terminate();
    throw Error("helper_protocol", "PFCS 帧流收到意外消息类型");
   }
   // Discard stale replies from an older worker generation or earlier request_id.
   if (f.worker_gen < last_worker_gen_ || f.request_id < req_id) {
    ++dropped_stale_replies_;
    adb.cost("pfcs_stale_replies_dropped");
    continue;
   }
   if (f.request_id > req_id) {
    closed_ = true;
    stream_->terminate();
    throw Error("helper_protocol", "PFCS 响应序号超出当前请求");
   }
   PfcsBatchResponse resp;
   try {
    resp = pfcs_decode_batch_resp(f, section_mask);
   } catch (...) {
    closed_ = true;
    stream_->terminate();
    throw;
   }
   last_worker_gen_ = std::max(last_worker_gen_, resp.worker_gen);
   // Do NOT touch last_lease_ns_ here: device lease is extended ONLY by explicit PFCS_KIND_LEASE.
   if (resp.flags & PFCS_FLAG_WORKER_RECYCLED) adb.cost("pfcs_worker_recycles");
   if (resp.flags & PFCS_FLAG_UNREAPED_DESCENDANT) {
    PfcsExit synth{};
    synth.worker_gen = resp.worker_gen;
    synth.flags = resp.flags;
    synth.reason = PFCS_EXIT_WORKER_FAILED;
    synth.unreaped_count = 1;
    last_exit_ = synth;
    closed_ = true;
    stream_->terminate();
    throw Error("pfcs_worker_unreaped", "设备端帧采集子进程组未能在时限内收净");
   }
   return resp;
  }
 }
 (void)close(50);
 throw Error("frame_query_timeout", "PFCS 帧批次查询超时，连续性窗口已关闭");
}

std::optional<PfcsExit> PfcsFrameStream::close(uint32_t drain_budget_ms) {
 // Consume any already-buffered EXIT (e.g., coalesced in the same TCP read as BATCH_RESP).
 while (!pending_frames_.empty()) {
  auto f = std::move(pending_frames_.front());
  pending_frames_.pop_front();
  if (f.kind == PFCS_KIND_EXIT) {
   try { last_exit_ = pfcs_decode_exit(f); } catch (...) {}
   break;
  }
 }
 const bool was_closed = closed_;
 closed_ = true;
 if (!stream_) return last_exit_;
 if (!last_exit_) {
  try {
   if (!was_closed && !stop_sent_) {
    auto stop_wire = pfcs_encode_stop(session_, drain_budget_ms);
    (void)stream_->write(stop_wire);
    stop_sent_ = true;
   }
   // Allow 300ms beyond device drain_budget_ms so the device's bounded 200ms
   // /proc pgrp verification scan + final EXIT frame always have time to arrive.
   // Always drain stdout even if write() failed or STOP was sent earlier mid-batch.
   const uint32_t wait_ms = (!was_closed || stop_sent_)
    ? std::clamp<uint32_t>(drain_budget_ms + 300u, 450u, 800u)
    : 20u;
   const uint64_t until = host_now_ns() + uint64_t(wait_ms) * 1000000ULL;
   std::vector<uint8_t> bytes;
   while (!last_exit_ && host_now_ns() < until) {
    if (stream_->read(bytes, 10)) {
     try {
      for (auto& f : decoder_.feed(bytes)) {
       if (f.kind == PFCS_KIND_EXIT) {
        last_exit_ = pfcs_decode_exit(f);
        break;
       }
      }
     } catch (...) { break; }
    } else if (stream_->exited()) {
     break;
    }
   }
  } catch (...) {}
 }
 stream_->terminate();
 stream_.reset();
 return last_exit_;
}

} // namespace perfcat
