<script lang="ts">
  import type { ActionKind, Todo } from "../types";
  import { api } from "../api";
  import { store } from "../store.svelte";
  import { fmtTime, kindLabels, toLocalInputValue } from "../util";
  import ImageThumb from "./ImageThumb.svelte";

  let { todo }: { todo: Todo } = $props();

  // ---------- 描述:防抖自动保存 ----------
  let desc = $state(todo.description);
  let saving = false;
  let timer: ReturnType<typeof setTimeout> | undefined;
  $effect(() => {
    // 外部变更(MCP 进程等)同步进来;正在保存时跳过,避免覆盖输入
    if (!saving && todo.description !== desc) desc = todo.description;
  });
  function onDescInput() {
    clearTimeout(timer);
    timer = setTimeout(async () => {
      if (desc === todo.description) return;
      saving = true;
      try {
        store.replace(await api.updateTodo(todo.id, { description: desc }));
      } catch (e) {
        store.showError(e);
      } finally {
        setTimeout(() => (saving = false), 400);
      }
    }, 600);
  }

  // ---------- 特殊操作 ----------
  let actionKind = $state<ActionKind>("openFolder");
  let actionValue = $state("");
  async function addAction(e: SubmitEvent) {
    e.preventDefault();
    const v = actionValue.trim();
    if (!v) return;
    try {
      store.replace(await api.addAction(todo.id, actionKind, v));
      actionValue = "";
    } catch (err) {
      store.showError(err);
    }
  }
  async function runAction(actionId: string) {
    try {
      await api.runAction(todo.id, actionId);
    } catch (e) {
      store.showError(e);
    }
  }
  async function removeAction(actionId: string) {
    try {
      store.replace(await api.removeAction(todo.id, actionId));
    } catch (e) {
      store.showError(e);
    }
  }

  // ---------- 图片 ----------
  async function pickImage() {
    try {
      await api.pickImage(todo.id);
    } catch (e) {
      store.showError(e);
    }
  }
  async function pasteImage() {
    try {
      await api.pasteImage(todo.id);
    } catch (e) {
      store.showError(e);
    }
  }

  // ---------- 提醒 ----------
  let reminderTime = $state("");
  async function addReminder(e: SubmitEvent) {
    e.preventDefault();
    if (!reminderTime) return;
    try {
      store.replace(await api.addReminder(todo.id, reminderTime));
      reminderTime = "";
    } catch (err) {
      store.showError(err);
    }
  }
  async function removeReminder(reminderId: string) {
    try {
      store.replace(await api.removeReminder(todo.id, reminderId));
    } catch (e) {
      store.showError(e);
    }
  }
  async function dismissPin(reminderId?: string) {
    try {
      store.replace(await api.dismissPin(todo.id, reminderId));
    } catch (e) {
      store.showError(e);
    }
  }
</script>

<div class="detail">
  <div>
    <h4>描述</h4>
    <textarea
      bind:value={desc}
      oninput={onDescInput}
      placeholder="补充说明,支持自动保存…"
    ></textarea>
  </div>

  <div class="timestamps">
    <span>创建:{fmtTime(todo.createdAt)}</span>
    <span>最后编辑:{fmtTime(todo.lastEditedAt)}</span>
    {#if todo.checkedAt}<span>完成:{fmtTime(todo.checkedAt)}</span>{/if}
  </div>

  <div>
    <h4>图片</h4>
    <div class="images">
      {#each todo.images as img (img.id)}
        <ImageThumb file={img.file} addedAt={img.addedAt} />
      {/each}
      <button class="btn small" onclick={pickImage}>选择图片…</button>
      <button class="btn small" onclick={pasteImage}>粘贴剪贴板图片</button>
    </div>
    {#if todo.images.length > 0 || store.expandedId === todo.id}
      <div class="hint">也可以把图片文件直接拖进窗口,会添加到当前展开的待办</div>
    {/if}
  </div>

  <div>
    <h4>特殊操作</h4>
    <form class="inline-form" onsubmit={addAction}>
      <select bind:value={actionKind}>
        <option value="openFolder">打开文件夹</option>
        <option value="openFile">打开文件</option>
        <option value="openTerminal">在终端打开</option>
        <option value="openLink">打开链接</option>
      </select>
      <input type="text" placeholder="路径或链接,如 C:\Work 或 https://…" bind:value={actionValue} />
      <button class="btn small" type="submit">添加</button>
    </form>
    {#each todo.actions as a (a.id)}
      <div class="item-row">
        <span class="tag">{kindLabels[a.kind] ?? a.kind}</span>
        <span class="grow">{a.value}</span>
        <button class="btn small" onclick={() => runAction(a.id)}>运行</button>
        <button class="btn small danger" onclick={() => removeAction(a.id)}>移除</button>
      </div>
    {/each}
  </div>

  <div>
    <h4>提醒</h4>
    <form class="inline-form" onsubmit={addReminder}>
      <input type="datetime-local" bind:value={reminderTime} />
      <button class="btn small" type="submit">添加提醒</button>
      {#if !reminderTime}
        <button
          class="btn small"
          type="button"
          onclick={() =>
            (reminderTime = toLocalInputValue(new Date(Date.now() + 60 * 60 * 1000)))}>
          一小时后
        </button>
      {/if}
    </form>
    {#each todo.reminders as r (r.id)}
      <div class="item-row">
        <span class="tag">{r.pinned ? "已置顶" : r.firedAt ? "已触发" : "待提醒"}</span>
        <span class="grow">
          {fmtTime(r.time)}
          {#if r.firedAt}
            <span class="sub"> · 触发于 {fmtTime(r.firedAt)}</span>
          {/if}
        </span>
        {#if r.pinned}
          <button class="btn small" onclick={() => dismissPin(r.id)}>关闭置顶</button>
        {/if}
        {#if !r.firedAt}
          <button class="btn small danger" onclick={() => removeReminder(r.id)}>移除</button>
        {/if}
      </div>
    {/each}
    <div class="hint">提醒到期会弹系统通知,并置顶在首页,可手动关闭置顶</div>
  </div>
</div>
