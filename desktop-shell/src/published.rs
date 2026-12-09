use serde_json::Value;
use std::path::PathBuf;
pub fn export_path(job:&Value,kind:&str)->Result<PathBuf,String>{
    if job["status"]!="succeeded" {return Err("只可打开已经校验发布的导出结果".into());}
    let root=PathBuf::from(job["published_dir"].as_str().ok_or("报告发布目录缺失")?).canonicalize().map_err(|e|e.to_string())?;
    let (key,name)=match kind {"html"=>("html_path","report.html"),"excel"=>("xlsx_path","raw.xlsx"),"directory"=>return Ok(root),_=>return Err("不支持的报告类型".into())};
    let path=PathBuf::from(job[key].as_str().ok_or("报告文件缺失")?).canonicalize().map_err(|e|e.to_string())?;
    if path.parent()!=Some(root.as_path())||path.file_name().and_then(|n|n.to_str())!=Some(name)||!path.is_file(){return Err("报告文件不属于已发布导出".into());}
    Ok(path)
}
pub fn save_directory_path(snapshot:&Value)->Result<PathBuf,String>{
    let raw=snapshot["save_directory"].as_str().filter(|s|!s.trim().is_empty()).ok_or("当前尚未确定本地数据目录")?;
    let path=PathBuf::from(raw);
    if !path.is_dir() {return Err("当前本地数据目录不存在或不可访问".into());}
    Ok(path)
}
pub fn base64(bytes:&[u8])->String{let alphabet=b"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";let mut out=String::with_capacity(bytes.len().div_ceil(3)*4);for chunk in bytes.chunks(3){let a=chunk[0] as u32;let b=*chunk.get(1).unwrap_or(&0) as u32;let c=*chunk.get(2).unwrap_or(&0) as u32;let bits=(a<<16)|(b<<8)|c;out.push(alphabet[((bits>>18)&63)as usize]as char);out.push(alphabet[((bits>>12)&63)as usize]as char);out.push(if chunk.len()>1{alphabet[((bits>>6)&63)as usize]as char}else{'='});out.push(if chunk.len()>2{alphabet[(bits&63)as usize]as char}else{'='});}out}
#[cfg(test)]mod tests{use super::*;use serde_json::json;
#[test]fn encoding(){assert_eq!(base64(b"f"),"Zg==");assert_eq!(base64(b"fo"),"Zm8=");assert_eq!(base64(b"foo"),"Zm9v");}
#[test]fn only_published_owned_files(){let dir=std::env::temp_dir().join(format!("perfcat-published-{}",std::process::id()));std::fs::create_dir_all(&dir).unwrap();std::fs::write(dir.join("report.html"),b"report").unwrap();let mut job=json!({"status":"queued","published_dir":dir,"html_path":dir.join("report.html")});assert!(export_path(&job,"html").is_err());job["status"]=json!("succeeded");assert!(export_path(&job,"html").is_ok());assert!(export_path(&job,"command").is_err());job["html_path"]=json!(dir.join("other.html"));assert!(export_path(&job,"html").is_err());std::fs::remove_file(dir.join("report.html")).unwrap();std::fs::remove_dir(dir).unwrap();}
#[test]fn save_directory_requires_existing_snapshot_directory(){
    let dir=std::env::temp_dir().join(format!("perfcat-save-dir-{}",std::process::id()));
    std::fs::create_dir_all(&dir).unwrap();
    let file=dir.join("not-a-dir.txt");
    std::fs::write(&file,b"x").unwrap();
    assert!(save_directory_path(&json!({})).is_err());
    assert!(save_directory_path(&json!({"save_directory":""})).is_err());
    assert!(save_directory_path(&json!({"save_directory":file})).is_err());
    assert!(save_directory_path(&json!({"save_directory":dir.join("missing")})).is_err());
    assert_eq!(save_directory_path(&json!({"save_directory":dir})).unwrap(),dir);
    std::fs::remove_file(file).unwrap();
    std::fs::remove_dir(dir).unwrap();
}}
