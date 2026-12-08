use serde_json::Value;
use std::io::{self, Read, Write};
use std::sync::OnceLock;

pub const PROTOCOL_VERSION: u64 = 1;
pub const MAX_FRAME_BYTES: usize = 1024 * 1024;
const SCHEMA_SOURCE: &str = include_str!("../../protocol/protocol.schema.json");
fn schema() -> &'static Value {
    static SCHEMA: OnceLock<Value> = OnceLock::new();
    SCHEMA.get_or_init(|| serde_json::from_str(SCHEMA_SOURCE).expect("checked-in protocol schema must parse"))
}

pub fn read_frame(reader: &mut impl Read) -> io::Result<Value> {
    let mut prefix = [0u8; 4];
    reader.read_exact(&mut prefix)?;
    let length = u32::from_le_bytes(prefix) as usize;
    if length == 0 || length > MAX_FRAME_BYTES {
        return Err(io::Error::new(io::ErrorKind::InvalidData, "控制消息长度不合法"));
    }
    let mut bytes = vec![0u8; length];
    reader.read_exact(&mut bytes)?;
    let value: Value = serde_json::from_slice(&bytes)
        .map_err(|e| io::Error::new(io::ErrorKind::InvalidData, e))?;
    if !value.is_object() || value["protocol_version"].as_u64() != Some(PROTOCOL_VERSION) {
        return Err(io::Error::new(io::ErrorKind::InvalidData, "Core 协议不兼容，请修复安装"));
    }
    Ok(value)
}

pub fn write_frame(writer: &mut impl Write, value: &Value) -> io::Result<()> {
    let bytes = serde_json::to_vec(value)?;
    if bytes.is_empty() || bytes.len() > MAX_FRAME_BYTES {
        return Err(io::Error::new(io::ErrorKind::InvalidInput, "控制消息超过 1 MiB"));
    }
    writer.write_all(&(bytes.len() as u32).to_le_bytes())?;
    writer.write_all(&bytes)?;
    writer.flush()
}

fn decimal(value: &Value) -> bool {
    value.as_str().is_some_and(|s| !s.is_empty() && (s == "0" || !s.starts_with('0')) && s.bytes().all(|b| b.is_ascii_digit()) && s.parse::<u64>().is_ok())
}

pub fn validate_command(command: &Value) -> Result<(), String> {
    if command["type"] != "command" || command["protocol_version"].as_u64() != Some(PROTOCOL_VERSION) {
        return Err("命令协议不兼容".into());
    }
    let definition = &schema()["$defs"]["command"];
    let fields = definition["properties"].as_object().expect("command schema properties");
    for field in definition["required"].as_array().expect("required fields") {
        if command.get(field.as_str().unwrap()).is_none() { return Err(format!("命令缺少 {field}")); }
    }
    for key in command.as_object().unwrap().keys() {
        if !fields.contains_key(key) { return Err(format!("未知控制字段 {key}")); }
    }
    for field in ["core_instance_id", "command_id", "name"] {
        let max_length = fields[field]["maxLength"].as_u64().unwrap_or(128) as usize;
        if command[field].as_str().is_none_or(|s| s.is_empty() || s.chars().count() > max_length) {
            return Err(format!("命令缺少有效 {field}"));
        }
    }
    if !fields["name"]["enum"].as_array().unwrap().contains(&command["name"]) { return Err("未知控制命令".into()); }
    if command["session_id"].as_str().is_some_and(|s| s.chars().count() > 128) { return Err("会话标识过长".into()); }
    if command.get("start_operation_id").is_some_and(|v| v.as_str().is_none_or(|s| s.is_empty() || s.chars().count() > 128)) { return Err("启动操作标识无效".into()); }
    if !command.get("session_id").is_some_and(|v| v.is_null() || v.is_string())
        || !decimal(&command["expected_control_revision"])
        || !decimal(&command["target_generation"])
        || !command["payload"].is_object()
    {
        return Err("命令字段不符合协议，请重新同步状态".into());
    }
    if matches!(command["name"].as_str(), Some("start" | "cancel_start"))
        && command["start_operation_id"].as_str().is_none_or(str::is_empty)
    {
        return Err("启动/取消缺少启动操作标识".into());
    }
    let bytes = serde_json::to_vec(command).map_err(|e| e.to_string())?;
    if bytes.len() > MAX_FRAME_BYTES { return Err("控制消息超过 1 MiB".into()); }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;
    use serde_json::json;

    #[test]
    fn utf8_length_is_bytes_and_fragmented_input_roundtrips() {
        let value = json!({"protocol_version":1,"type":"event","text":"手机已连接","timestamp":"18446744073709551615"});
        let mut bytes = Vec::new();
        write_frame(&mut bytes, &value).unwrap();
        assert_eq!(u32::from_le_bytes(bytes[..4].try_into().unwrap()) as usize, bytes.len()-4);
        assert_eq!(read_frame(&mut bytes.as_slice()).unwrap(), value);
    }
    #[test]
    fn malformed_or_oversize_prefix_rejected_before_body_allocation() {
        for len in [0, MAX_FRAME_BYTES as u32 + 1, u32::MAX] {
            assert_eq!(read_frame(&mut len.to_le_bytes().as_slice()).unwrap_err().kind(), io::ErrorKind::InvalidData);
        }
        assert!(read_frame(&mut &[5,0,0,0,b'{'][..]).is_err());
    }
    #[test]
    fn protocol_mismatch_and_non_utf8_rejected() {
        let mut bytes = Vec::new();
        write_frame(&mut bytes, &json!({"protocol_version":2})).unwrap();
        assert!(read_frame(&mut bytes.as_slice()).is_err());
        assert!(read_frame(&mut &[1,0,0,0,0xff][..]).is_err());
    }
    #[test]
    fn command_must_use_decimal_revisions_and_operation_identity() {
        let mut cmd = json!({"type":"command","protocol_version":1,"core_instance_id":"c","command_id":"id","session_id":null,"expected_control_revision":"0","target_generation":"0","name":"start","payload":{}});
        assert!(validate_command(&cmd).is_err());
        cmd["start_operation_id"] = "op".into();
        assert!(validate_command(&cmd).is_ok());
        cmd["target_generation"] = 9007199254740993u64.into();
        assert!(validate_command(&cmd).is_err());
    }
}
