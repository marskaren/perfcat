use serde_json::Value;

// UI timing is diagnostic evidence, never a source of collection state. Keep
// its payload bounded and explicit rather than accepting arbitrary frontend logs.
pub fn validate(timing: &Value) -> Result<(), &'static str> {
    let object=timing.as_object().ok_or("invalid UI timing object")?;
    let required=["schema","measurement","ui_context_id","core_instance_id","start_operation_id","session_id","outcome","ui_elapsed_ms","ui_click_to_recording_ms"];
    let allowed=["schema","measurement","ui_context_id","core_instance_id","start_operation_id","session_id","outcome","ui_elapsed_ms","ui_click_to_recording_ms","ui_click_to_first_formal_fps_ms"];
    if required.iter().any(|key|!object.contains_key(*key))||object.keys().any(|key|!allowed.contains(&key.as_str())) {return Err("invalid UI timing fields");}
    if timing["schema"]!=1||timing["measurement"]!="click_handler_to_recording_commit" {return Err("unsupported UI timing schema");}
    let identity=|key:&str| timing[key].as_str().is_some_and(|s|!s.is_empty()&&s.len()<=128&&s.bytes().all(|b|b.is_ascii_alphanumeric()||b==b'-'||b==b'_'));
    if !identity("ui_context_id")||!identity("core_instance_id")||!identity("start_operation_id") {return Err("invalid UI timing identity");}
    let elapsed=timing["ui_elapsed_ms"].as_f64().ok_or("invalid UI timing duration")?;
    if !elapsed.is_finite()||!(0.0..=86_400_000.0).contains(&elapsed) {return Err("UI timing duration outside budget");}
    let outcome=timing["outcome"].as_str().ok_or("invalid UI timing outcome")?;
    if !matches!(outcome,"clicked"|"request_error"|"recording"|"first_formal_fps"|"cancelled"|"failed"|"timed_out"|"interrupted") {return Err("invalid UI timing outcome");}
    let fps_field=object.get("ui_click_to_first_formal_fps_ms");
    if outcome=="recording" {
        if !identity("session_id")||timing["ui_click_to_recording_ms"].as_f64()!=Some(elapsed)||fps_field.is_some_and(|v|!v.is_null()) {return Err("recording timing requires its session and duration");}
    } else if outcome=="first_formal_fps" {
        if !identity("session_id")||!timing["ui_click_to_recording_ms"].is_null()||fps_field.and_then(Value::as_f64)!=Some(elapsed) {return Err("first_formal_fps timing requires its session and duration");}
    } else if !timing["session_id"].is_null()||!timing["ui_click_to_recording_ms"].is_null()||fps_field.is_some_and(|v|!v.is_null()) {return Err("non-recording outcome cannot claim recording duration");}
    if outcome=="clicked"&&elapsed!=0.0 {return Err("click timing must begin at zero");}
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;
    use serde_json::json;
    fn click()->Value {json!({"schema":1,"measurement":"click_handler_to_recording_commit","ui_context_id":"ui-1","core_instance_id":"core-1","start_operation_id":"op-1","session_id":null,"outcome":"clicked","ui_elapsed_ms":0.0,"ui_click_to_recording_ms":null,"ui_click_to_first_formal_fps_ms":null})}
    #[test]
    fn accepts_separate_ui_clock_and_outcomes() {
        let mut value=click();assert!(validate(&value).is_ok());
        for status in ["request_error","cancelled","failed","timed_out","interrupted"] {value["outcome"]=json!(status);value["ui_elapsed_ms"]=json!(1234.5);assert!(validate(&value).is_ok());}
        value["outcome"]=json!("recording");value["session_id"]=json!("session-1");value["ui_click_to_recording_ms"]=json!(1234.5);assert!(validate(&value).is_ok());
        value["outcome"]=json!("first_formal_fps");value["ui_click_to_recording_ms"]=json!(null);value["ui_click_to_first_formal_fps_ms"]=json!(1450.25);value["ui_elapsed_ms"]=json!(1450.25);assert!(validate(&value).is_ok());
        // Legacy 9-field payload without ui_click_to_first_formal_fps_ms stays valid for non-first_formal_fps outcomes.
        let legacy=json!({"schema":1,"measurement":"click_handler_to_recording_commit","ui_context_id":"ui-1","core_instance_id":"core-1","start_operation_id":"op-1","session_id":null,"outcome":"clicked","ui_elapsed_ms":0.0,"ui_click_to_recording_ms":null});
        assert!(validate(&legacy).is_ok());
    }
    #[test]
    fn rejects_false_success_and_unbounded_payloads() {
        let mut value=click();value["outcome"]=json!("recording");assert!(validate(&value).is_err());
        value=click();value["outcome"]=json!("first_formal_fps");value["session_id"]=json!("session-1");assert!(validate(&value).is_err());
        value=click();value["outcome"]=json!("first_formal_fps");value["session_id"]=json!("session-1");value["ui_elapsed_ms"]=json!(500.0);value["ui_click_to_recording_ms"]=json!(500.0);value["ui_click_to_first_formal_fps_ms"]=json!(500.0);assert!(validate(&value).is_err());
        value=click();value["ui_click_to_recording_ms"]=json!(0);assert!(validate(&value).is_err());
        value=click();value["ui_click_to_first_formal_fps_ms"]=json!(0);assert!(validate(&value).is_err());
        value=click();value["core_instance_id"]=json!("x".repeat(129));assert!(validate(&value).is_err());
        value=click();value["unexpected"]=json!("arbitrary log");assert!(validate(&value).is_err());
        value=click();value["ui_elapsed_ms"]=json!(-1);assert!(validate(&value).is_err());
        value=click();value["outcome"]=json!("failed");value["ui_elapsed_ms"]=json!(86_400_001);assert!(validate(&value).is_err());
    }
}
