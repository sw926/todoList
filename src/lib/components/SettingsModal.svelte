<script lang="ts">
  import { api } from "../api";
  import { store } from "../store.svelte";

  let dataDir = $state("");
  let version = $state("");

  $effect(() => {
    if (store.settingsOpen) {
      api
        .getMeta()
        .then((m) => {
          dataDir = m.dataDir;
          version = m.version;
        })
        .catch((e) => store.showError(e));
    }
  });

  async function setCloseToTray(v: boolean) {
    try {
      store.data.settings = await api.updateSettings({ closeToTray: v });
    } catch (e) {
      store.showError(e);
    }
  }

  async function setAutostart(v: boolean) {
    try {
      store.data.settings = await api.updateSettings({ autostart: v });
    } catch (e) {
      store.showError(e);
    }
  }

  async function setTheme(v: boolean) {
    try {
      store.data.settings = await api.updateSettings({ theme: v ? "dark" : "light" });
    } catch (e) {
      store.showError(e);
    }
  }

  async function setTerminal(v: string) {
    try {
      store.data.settings = await api.updateSettings({ terminal: v });
    } catch (e) {
      store.showError(e);
    }
  }
</script>

<div class="overlay" onclick={() => (store.settingsOpen = false)}>
  <div class="modal" onclick={(e) => e.stopPropagation()}>
    <h2>设置{version ? ` · v${version}` : ""}</h2>

    <div class="setting-row">
      <span class="col">
        <b>终端程序</b>
        <small>「在终端打开」操作使用的终端;wt / cmd / PowerShell 仅 Windows 生效</small>
      </span>
      <select
        value={store.data.settings.terminal}
        onchange={(e) => setTerminal(e.currentTarget.value)}
      >
        <option value="auto">自动(优先 Windows Terminal)</option>
        <option value="wt">Windows Terminal</option>
        <option value="cmd">命令提示符 (cmd)</option>
        <option value="powershell">PowerShell</option>
      </select>
    </div>

    <label class="setting-row">
      <span class="col">
        <b>深色主题</b>
        <small>界面在浅色与深色之间切换,即时生效并持久保存</small>
      </span>
      <input
        type="checkbox"
        checked={store.data.settings.theme === "dark"}
        onchange={(e) => setTheme(e.currentTarget.checked)}
      />
    </label>

    <label class="setting-row">
      <span class="col">
        <b>关闭按钮最小化到托盘</b>
        <small>关闭窗口后应用驻留后台,提醒照常弹出;通过托盘图标重新打开</small>
      </span>
      <input
        type="checkbox"
        checked={store.data.settings.closeToTray}
        onchange={(e) => setCloseToTray(e.currentTarget.checked)}
      />
    </label>

    <label class="setting-row">
      <span class="col">
        <b>开机自动启动</b>
        <small>登录 Windows 后自动在后台运行</small>
      </span>
      <input
        type="checkbox"
        checked={store.data.settings.autostart}
        onchange={(e) => setAutostart(e.currentTarget.checked)}
      />
    </label>

    <div class="data-dir">数据目录:{dataDir || "…"}</div>

    <div>
      <button class="btn primary" onclick={() => (store.settingsOpen = false)}>关闭</button>
    </div>
  </div>
</div>
