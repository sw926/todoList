#!/usr/bin/env python3
"""Todo2 MCP stdio 冒烟测试:顺序请求-响应配对,校验关键行为。

用法: python3 scripts/mcp-smoke.py [二进制路径]
以独立 HOME 运行,数据写入临时目录,不污染真实数据。
"""
import json
import os
import shutil
import subprocess
import sys
import tempfile

BIN = sys.argv[1] if len(sys.argv) > 1 else os.path.join(
    "src-tauri", "target", "debug", "todo2"
)
if not os.path.exists(BIN):
    print("二进制不存在:", BIN, "请先 cargo build", file=sys.stderr)
    sys.exit(2)

HOME = tempfile.mkdtemp(prefix="todo2-smoke-")
fails = []
_proc = None
_counter = 0


def check(name, cond, detail=""):
    if cond:
        print("PASS:", name)
    else:
        fails.append(name)
        print("FAIL:", name, detail)


def start():
    global _proc
    env = dict(os.environ, HOME=HOME)
    _proc = subprocess.Popen(
        [BIN, "mcp"],
        stdin=subprocess.PIPE,
        stdout=subprocess.PIPE,
        stderr=subprocess.DEVNULL,
        text=True,
        bufsize=1,
        env=env,
    )


def send(method, params=None, notification=False):
    global _counter
    obj = {"jsonrpc": "2.0", "method": method}
    if not notification:
        _counter += 1
        obj["id"] = _counter
    if params is not None:
        obj["params"] = params
    _proc.stdin.write(json.dumps(obj) + "\n")
    _proc.stdin.flush()
    return _counter


def call(method, params=None):
    """发送请求并等待同 id 响应,返回完整响应对象"""
    rid = send(method, params)
    while True:
        line = _proc.stdout.readline()
        if not line:
            raise AssertionError("server 关闭了 stdout")
        msg = json.loads(line)
        if msg.get("id") == rid:
            return msg


def call_tool(name, arguments):
    """call_tool 并解析 content[0].text 为 JSON"""
    resp = call("tools/call", {"name": name, "arguments": arguments})
    if "error" in resp:
        return resp, None
    result = resp["result"]
    if result.get("isError"):
        return resp, None
    return resp, json.loads(result["content"][0]["text"])


try:
    start()
    print("=== MCP 冒烟测试({}) ===".format(BIN))

    r = call("initialize", {
        "protocolVersion": "2025-03-26",
        "capabilities": {},
        "clientInfo": {"name": "smoke", "version": "0"},
    })
    check("initialize 返回 serverInfo", r["result"]["serverInfo"]["name"] == "todolist", str(r)[:200])
    send("notifications/initialized", notification=True)

    tools = call("tools/list")["result"]["tools"]
    names = {t["name"] for t in tools}
    expected = {
        "list_todos", "get_todo", "add_todo", "update_todo", "check_todo",
        "uncheck_todo", "hide_todo", "unhide_todo", "add_reminder",
        "remove_reminder", "dismiss_pin", "add_action",
    }
    check("tools/list 包含全部 12 个工具", expected <= names, str(names))
    check("刻意不提供删除类工具", not any("delete" in n for n in names))

    _, todo = call_tool("add_todo", {
        "title": "冒烟测试条目",
        "description": "由脚本创建",
        "actions": [{"kind": "openLink", "value": "https://example.com"}],
    })
    check("add_todo 返回新待办", todo and todo["title"] == "冒烟测试条目")
    check("add_todo 时间戳齐全", todo and all(
        todo.get(k) for k in ("createdAt", "lastEditedAt")))
    check("add_todo 分组字段就绪", todo and bool(todo.get("sortDay")) and isinstance(todo.get("order"), (int, float)), str(todo)[:200])
    check("add_todo 附带操作创建成功", todo and todo["actions"][0]["value"] == "https://example.com")
    tid = todo["id"]

    _, t = call_tool("check_todo", {"id": tid})
    check("check_todo 勾选并记录完成时间", t["checked"] and t["checkedAt"])
    check("check 不改动创建时间", t["createdAt"] == todo["createdAt"])

    _, lst = call_tool("list_todos", {"filter": "all"})
    check("list all 可见", any(x["id"] == tid for x in lst))
    _, lst = call_tool("list_todos", {"filter": "checked"})
    check("list checked 可见", any(x["id"] == tid for x in lst))
    _, lst = call_tool("list_todos", {"filter": "hidden"})
    check("未隐藏前不出现在 hidden", not any(x["id"] == tid for x in lst))

    _, t = call_tool("hide_todo", {"id": tid})
    check("hide_todo 隐藏", t["hidden"])
    _, lst = call_tool("list_todos", {"filter": "hidden"})
    check("list hidden 可见", any(x["id"] == tid for x in lst))
    _, t = call_tool("unhide_todo", {"id": tid})
    check("unhide_todo 恢复", not t["hidden"])

    _, t = call_tool("update_todo", {"id": tid, "description": "脚本改写"})
    check("update_todo 更新描述", t["description"] == "脚本改写")
    check("update_todo 刷新最后编辑时间", t["lastEditedAt"] > t["createdAt"])

    resp, _ = call_tool("check_todo", {"id": "no-such-id"})
    check("不存在 id 返回错误", resp.get("error") and "未找到" in resp["error"]["message"], str(resp)[:200])

    resp, _ = call_tool("add_reminder", {"todoId": tid, "time": "not a time"})
    check("非法时间报错", resp.get("error") and "无法解析时间" in resp["error"]["message"], str(resp)[:200])

    _, t = call_tool("add_reminder", {"todoId": tid, "time": "2030-01-01 09:30"})
    rem = t["reminders"][0]
    check("add_reminder 成功", rem["time"].startswith("2030-01-01"))
    _, t = call_tool("remove_reminder", {"todoId": tid, "reminderId": rem["id"]})
    check("remove_reminder 成功", t["reminders"] == [])

    _, t = call_tool("uncheck_todo", {"id": tid})
    check("uncheck_todo 取消勾选", not t["checked"] and t["checkedAt"] is None)

    # 落盘校验(macOS 数据目录在 $HOME/Library/Application Support)
    data_path = os.path.join(HOME, "Library", "Application Support", "todolist", "todos.json")
    check("todos.json 落盘", os.path.exists(data_path), data_path)
    if os.path.exists(data_path):
        with open(data_path) as f:
            data = json.load(f)
        on_disk = next((x for x in data["todos"] if x["id"] == tid), None)
        check("落盘数据与响应一致", on_disk and on_disk["title"] == "冒烟测试条目")

    _proc.stdin.close()
    _proc.wait(timeout=10)
    check("stdin 关闭后 server 正常退出", _proc.returncode == 0, str(_proc.returncode))
finally:
    if _proc and _proc.poll() is None:
        _proc.kill()
    shutil.rmtree(HOME, ignore_errors=True)

print("=== {} ===".format("冒烟测试全部通过" if not fails else "冒烟测试失败: " + ", ".join(fails)))
sys.exit(1 if fails else 0)
