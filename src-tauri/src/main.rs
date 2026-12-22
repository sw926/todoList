// Prevents additional console window on Windows in release, DO NOT REMOVE!!
#![cfg_attr(not(debug_assertions), windows_subsystem = "windows")]

fn main() {
    // `todo2 mcp`:无头 stdio MCP server,供 agent 调用;
    // 交互式控制台在 windows_subsystem 下不可用,但管道/重定向 stdio 正常工作
    let args: Vec<String> = std::env::args().collect();
    if args.get(1).map(String::as_str) == Some("mcp") {
        todo2_lib::mcp::run_mcp();
        return;
    }
    todo2_lib::run()
}
