#ifdef PERFCAT_BUILD_EXPORT
void Coordinator::submit_report(const json &c, json r) {
  const auto &p = c.at("payload");
  freeze_report_attachments(r, p);
  auto job = exports_->submit(
      r, storage_.record_path(r) / "session.sqlite",
      report_output_path(reports_directory_, p, "output_dir"),
      c.at("command_id"), p.value("output_dir", "").empty() ? "reports" : "");
  response(c, {{"job_id", job.at("job_id")},
               {"job", exports_->get(job.at("job_id"))}});
  emit();
}
#endif

void Coordinator::handle_target(const json &c, const std::string &name,
                                const json &p, uint64_t now) {
  if (name == "list_devices") {
    async(c, name, [adb = adb_] { return adb.logical_devices(); });
    return;
  }
  if (name == "list_apps") {
    auto serial = p.at("serial").get<std::string>();
    async(c, name,
          [adb = adb_, serial, include = p.value("include_system", false)] {
            return adb.apps(serial, include);
          });
    return;
  }
  if (name == "select_target") {
    require_revision(c);
    if (active(lifecycle_) || probe_command_ || !wireless_jobs_.empty())
      throw Error("busy", "测试、能力检查或无线操作期间不能更换目标");
    auto serial = p.at("serial").get<std::string>(),
         package = p.at("package").get<std::string>();
    auto previous_target = target_;
    auto pid = p.value("pid", "");
    json expected_candidate = nullptr;
    if (pending_process_choices_.is_object() &&
        pending_process_choices_["serial"] == serial &&
        pending_process_choices_["package"] == package) {
      for (const auto &candidate : pending_process_choices_["candidates"])
        if (candidate["pid"] == pid)
          expected_candidate = candidate;
    } else
      pending_process_choices_ = nullptr;
    if (!target_.is_null())
      select_target_candidates_ = capabilities_;
    selected_serial_ = serial;
    generation_++;
    revision_++;
    target_ = nullptr;
    frame_capability_ = nullptr;
    capabilities_ = caps_unavailable("正在核实目标身份");
    async(c, name,
          [adb = adb_, serial, package, previous_target, pid,
           expected_candidate, helper = helper_path_] {
            auto result = preserve_frame_selection(
                previous_target,
                adb.target(serial, package, true, pid, expected_candidate));
            if (!helper.empty()) {
              try {
                result["helper_sha256"] = adb.component_hash(helper);
              } catch (...) {
              }
            }
            return result;
          });
    emit();
    return;
  }
  if (name == "select_window") {
    require_revision(c);
    if (active(lifecycle_) || probe_command_ || target_.is_null())
      throw Error("busy", "请在测试结束且能力检查完成后选择窗口");
    const auto layer_name = p.at("layer_name").get<std::string>();
    if (!layer_name.empty()) {
      bool eligible = false;
      std::string layer_id;
      if (frame_capability_.is_object())
        for (const auto &candidate :
             frame_capability_.value("candidates", json::array()))
          if (candidate.value("layer_name", "") == layer_name &&
              candidate.value("eligible", false)) {
            eligible = true;
            layer_id = candidate.value("layer_id", "");
          }
      if (!eligible)
        throw Error("window_not_verified",
                    "所选窗口未通过归属与可见性验证，请重新检查能力");
      target_["frame_selection"] =
          bind_frame_selection(target_, layer_name, layer_id);
    } else
      target_.erase("frame_selection");
    generation_++;
    revision_++;
    probe_at_ = 0;
    for (auto &cap : capabilities_)
      if (frame_metric(cap.at("id").get<std::string>())) {
        cap["available"] = false;
        cap["state"] = "unknown";
        cap["reason"] = "窗口选择已变化，请重新检查帧能力";
        cap.erase("identity");
        cap.erase("checked_host_ns");
      }
    select_target_candidates_.erase(
        std::remove_if(
            select_target_candidates_.begin(), select_target_candidates_.end(),
            [](const json &v) { return frame_metric(v.value("id", "")); }),
        select_target_candidates_.end());
    frame_capability_ = nullptr;
    response(c, {{"target", target_}});
    emit();
    return;
  }
  if (name == "probe") {
    require_revision(c);
    if (active(lifecycle_) || probe_command_ || !wireless_jobs_.empty() ||
        target_.is_null())
      throw Error("not_ready", "请先选择可运行应用，等待当前操作结束");
    probe_command_ = c;
    probe_at_ = now;
    probe_timeout_sent_ = false;
    probe_task_ = new_task("diagnostic", now + 15000000000ULL);
    probe_helper_done_ = false;
    probe_frame_done_ = false;
    frame_capability_ = nullptr;
    async(c, "frame_probe",
          [adb = adb_.scoped(probe_task_), helper = helper_path_,
           target = target_,
           g = generation_] { return probe_frames(adb, helper, target, g); });
    auto sid = "probe_" + unique_id();
    probe_ = std::make_unique<HelperRun>(
        adb_.scoped(probe_task_), helper_path_, target_, sid,
        std::vector<std::string>{"app_cpu", "system_cpu", "app_rss", "battery",
                                 "cpu_frequency", "system_network", "app_pss",
                                 "battery_power", "battery_charge",
                                 "battery_energy", "thermal"},
        [this, sid, g = generation_](std::string k, json d) {
          enqueue(sid, std::move(k), g, std::move(d));
        },
        true);
    return;
  }
}

void Coordinator::handle_session(const json &c, const std::string &name,
                                 const json &p, uint64_t now) {
  if (name == "start") {
    start(c);
    return;
  }
  if (name == "cancel_start") {
    auto operation = c.at("start_operation_id").get<std::string>();
    if (operation_active() &&
        operation == start_operation_.value("start_operation_id", "")) {
      fail_start("cancelled", "用户取消开始", now);
      response(c, operation_snapshot(now));
      return;
    }
    auto prior = storage_.operation(instance_, operation);
    if (!prior) {
      storage_.save_operation(instance_, operation,
                              {{"cancelled", true}, {"session_id", nullptr}});
      response(c, {{"cancelled", true}, {"session_id", nullptr}});
      return;
    }
    if (!session_.is_null() &&
        session_.value("start_operation_id", "") == operation &&
        active(lifecycle_))
      stop(first_committed_ ? "user_stop" : "user_cancel_start", now);
    response(c, storage_.operation(instance_, operation).value_or(*prior));
    return;
  }
  if (name == "stop") {
    if (operation_active()) {
      fail_start("cancelled", "用户取消开始", now);
      response(c, operation_snapshot(now));
      return;
    }
    if (session_.is_null() || c.at("session_id") != session_["id"])
      throw Error("session_mismatch", "此结束命令不属于当前测试");
    stop("user_stop", now);
    response(c, {{"session_id", session_["id"]}, {"lifecycle", lifecycle_}});
    return;
  }
}

void Coordinator::handle_history(const json &c, const std::string &name,
                                 const json &p, uint64_t now) {
  if (name == "list_history") {
    async(c, name, [this, p] {
      return storage_.history(p.value("offset", 0U), p.value("limit", 50U),
                              p.value("query", ""),
                              p.value("filters", json::object()));
    });
    return;
  }
  if (name == "read_record") {
    if (record_maintenance_busy(p.at("record_id")))
      throw Error("maintenance_busy", "记录维护进行中，请稍后读取");
    std::optional<std::pair<double, double>> range;
    if (p.contains("interval"))
      range = {{p["interval"].at("from_ms").get<double>(),
                p["interval"].at("to_ms").get<double>()}};
    async(c, "read_record", [this, p, range] {
      return storage_.read(p.at("record_id").get<std::string>(),
                           p.value("offset", 0U), p.value("limit", 1000U),
                           range);
    });
    return;
  }
  if (name == "compare_records") {
    if (record_maintenance_busy(p.at("record_a")) ||
        record_maintenance_busy(p.at("record_b")))
      throw Error("maintenance_busy", "所选记录正在维护，请稍后对比");
    async(c, "compare_records", [this, p] {
      auto range =
          [&](const char *key) -> std::optional<std::pair<double, double>> {
        if (!p.contains(key) || p[key].is_null())
          return std::nullopt;
        return {{p[key].at("from_ms").get<double>(),
                 p[key].at("to_ms").get<double>()}};
      };
      auto a = storage_.read(p.at("record_a"), 0, 0, range("interval_a")),
           b = storage_.read(p.at("record_b"), 0, 0, range("interval_b"));
      capture_policy::require_revisions(p, a.at("record"), b.at("record"));
      return compare_records(a, b, p.value("options", json::object()));
    });
    return;
  }
}

void Coordinator::handle_report(const json &c, const std::string &name,
                                const json &p, uint64_t now) {
#ifdef PERFCAT_BUILD_EXPORT
  if (name == "export_comparison") {
    if (maintenance_blocking())
      throw Error("maintenance_busy", "记录维护进行中，请稍后导出");
    auto a = storage_.record(p.at("record_a")),
         r = storage_.record(p.at("record_b"));
    capture_policy::require_revisions(p, a, r);
    if (r.value("lifecycle", "") != "ended" ||
        a.value("lifecycle", "") != "ended")
      throw Error("record_unsealed", "请先结束并保存两条记录");
    a["_report_interval"] = p.value("interval_a", json(nullptr));
    r["_report_interval"] = p.value("interval_b", json(nullptr));
    if (p.contains("selection_a"))
      a["_report_selection"] = p["selection_a"];
    if (p.contains("selection_b"))
      r["_report_selection"] = p["selection_b"];
    a["_report_selected_only"] = r["_report_selected_only"] =
        p.value("selected_only", false);
    r["_comparison"] = {{"a_record", a},
                        {"options", p.value("options", json::object())}};
    r["_comparison_database"] =
        utf8_path(storage_.record_path(a) / "session.sqlite");
    r["source_record_ids"] = json::array({a["id"], r["id"]});
    submit_report(c, std::move(r));
    return;
  }
  if (name == "export_report") {
    if (maintenance_blocking())
      throw Error("maintenance_busy", "记录维护进行中，请稍后导出");
    auto id = p.at("record_id").get<std::string>();
    auto r = storage_.record(id);
    if (r.value("lifecycle", "") != "ended" ||
        r.value("sealed_data_revision", "0") == "0")
      throw Error("record_unsealed", "请先结束并保存这条记录");
    r["_report_interval"] = p.value("interval", json(nullptr));
    if (p.contains("selection"))
      r["_report_selection"] = p["selection"];
    r["_report_selected_only"] = p.value("selected_only", false);
    submit_report(c, std::move(r));
    return;
  }
  if (name == "get_export") {
    response(c, exports_->get(p.at("job_id")));
    return;
  }
  if (name == "cancel_export") {
    response(c, exports_->cancel(p.at("job_id")));
    emit();
    return;
  }
  if (name == "retry_export") {
    response(c, exports_->retry(p.at("job_id")));
    emit();
    return;
  }
#else
  if (name == "export_report" || name == "export_comparison" ||
      name == "get_export" || name == "cancel_export" || name == "retry_export")
    throw Error("export_not_ready", "此构建未包含报告worker");
#endif
}

#include "coordinator_wireless.inc"

#include "coordinator_conditions_commands.inc"

#include "coordinator_workspace.inc"

#include "coordinator_attachments.inc"

#include "coordinator_maintenance_commands.inc"
