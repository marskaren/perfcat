#pragma once
#include "adb.hpp"
#include "frame_drain.hpp"
#include "pfcs_wire.h"
#include <deque>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace perfcat {

struct PfcsFrame {
 uint16_t kind{};
 uint32_t request_id{};
 uint32_t worker_gen{};
 uint32_t flags{};
 std::vector<uint8_t> payload;
};

struct PfcsHello {
 uint64_t boot_ns{};
 uint64_t mono_ns{};
 bool binder_ready{};
 bool dumpsys_pdeathsig_safe{};
 uint32_t lease_ms{};
 uint32_t worker_pid{};
 uint32_t worker_gen{};
 std::string session;
};

struct PfcsSection {
 uint16_t id{};
 uint16_t status{};
 std::string data;
};

struct PfcsBatchResponse {
 uint32_t request_id{};
 uint32_t worker_gen{};
 uint32_t flags{};
 uint64_t boot_before{};
 uint64_t mono_before{};
 uint64_t boot_after{};
 uint64_t mono_after{};
 uint32_t backend_id{};
 uint32_t command_count{};
 uint32_t parallelism{};
 std::map<uint16_t, PfcsSection> sections;
 size_t raw_bytes{};
};

struct PfcsExit {
 uint64_t boot_ns{};
 uint32_t reason{};
 uint32_t unreaped_count{};
 uint32_t worker_gen{};
 uint32_t flags{};
};

std::vector<uint8_t> pfcs_encode_frame(uint16_t kind, uint32_t request_id, uint32_t worker_gen,
                                       uint32_t flags, const std::vector<uint8_t>& payload);
std::vector<uint8_t> pfcs_encode_lease(const std::string& session);
std::vector<uint8_t> pfcs_encode_stop(const std::string& session, uint32_t drain_budget_ms);
std::vector<uint8_t> pfcs_encode_batch_req(uint32_t request_id, uint32_t pid, uint32_t section_mask,
                                           uint32_t deadline_ms, const std::string& latency_layer = {},
                                           const std::string& window_filter = {});

class PfcsDecoder {
 std::vector<uint8_t> buffer_;
public:
 std::vector<PfcsFrame> feed(const std::vector<uint8_t>& bytes);
 bool has_buffered_bytes() const { return !buffer_.empty(); }
 void clear() { buffer_.clear(); }
};

PfcsHello pfcs_decode_hello(const PfcsFrame& frame);
PfcsBatchResponse pfcs_decode_batch_resp(const PfcsFrame& frame, uint32_t expected_mask = 0);
PfcsExit pfcs_decode_exit(const PfcsFrame& frame);
std::string pfcs_backend_name(uint32_t backend_id);
std::string pfcs_status_name(uint16_t status);

class PfcsFrameStream {
 std::string session_;
 std::shared_ptr<std::atomic<bool>> cancel_flag_{std::make_shared<std::atomic<bool>>(false)};
 std::unique_ptr<AdbStream> stream_;
 PfcsDecoder decoder_;
 std::deque<PfcsFrame> pending_frames_;
 PfcsHello hello_{};
 uint32_t next_request_id_{0};
 uint32_t last_worker_gen_{0};
 uint64_t last_lease_ns_{0};
 uint64_t lease_renew_interval_ns_{2000000000ULL};
 uint32_t dropped_stale_replies_{0};
 std::optional<PfcsExit> last_exit_;
 bool closed_{true};
 bool stop_sent_{false};
public:
 PfcsFrameStream(const Adb& adb, const std::string& serial, const std::string& deployed_path,
                 const std::string& session, uint32_t connect_timeout_ms, const FrameStop* stop = nullptr,
                 const std::string& backend_override = {}, uint32_t lease_renew_interval_ms = 2000u);
 ~PfcsFrameStream();

 PfcsFrameStream(const PfcsFrameStream&) = delete;
 PfcsFrameStream& operator=(const PfcsFrameStream&) = delete;

 bool alive() const { return !closed_ && stream_ && !stream_->exited(); }
 bool stop_sent() const { return stop_sent_; }
 const PfcsHello& hello() const { return hello_; }
 const std::optional<PfcsExit>& last_exit() const { return last_exit_; }
 uint32_t dropped_stale_replies() const { return dropped_stale_replies_; }

 void maybe_renew_lease(const Adb& adb);
 PfcsBatchResponse request_batch(const Adb& adb, uint32_t pid, uint32_t section_mask,
                                 const std::string& latency_layer, uint32_t deadline_ms,
                                 const FrameStop* stop = nullptr, const std::string& window_filter = {});
 std::optional<PfcsExit> close(uint32_t drain_budget_ms = 200);
};

} // namespace perfcat
