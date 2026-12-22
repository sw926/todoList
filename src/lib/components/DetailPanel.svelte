<script lang="ts">
  import type { ActionKind, Todo } from "../types";
  import { api } from "../api";
  import { store } from "../store.svelte";
  import { fmtTime, kindIcons, kindLabels, toLocalInputValue } from "../util";
  import ImageThumb from "./ImageThumb.svelte";

  let { todo }: { todo: Todo } = $props();

  // ---------- 描述:默认展示态,点「编辑」进入编辑,失焦保存 ----------

  let editing = $state(false);
  let desc = $state(todo.description);
  let saving = false;
  $effect(() => {
    // 外部变更(MCP 进程等)同步进来;正在保存时跳过,避免覆盖输入
    if (!editing && !saving && todo.description !== desc) desc = todo.description;
  });

  function startEdit() {
    desc = todo.description;
    editing = true;
  }

  async function finishEdit() {
    editing = false;
    if (desc === todo.description) return;
    saving = true;
    try {
      store.replace(await api.updateTodo(todo.id, { description: desc }));
    } catch (e) {
      store.showError(e);
    } finally {
      setTimeout(() => (saving = false), 400);
    }
  }

  // ---------- 添加菜单:图片 / 链接 / 提醒 ----------

  let menuOpen = $state(false);
  let addMode = $state<"link" | "reminder" | null>(null);
  let linkUrl = $state("");
  let reminderTime = $state("");

  function startAdd(mode: "link" | "reminder") {
    menuOpen = false;
    addMode = mode;
    linkUrl = "";
    reminderTime = "";
  }

  async function addImage() {
    menuOpen = false;
    try {
      await api.pickImage(todo.id);
    } catch (e) {
      store.showError(e);
    }
  }

  /** 文件夹 / 文件 / 终端:弹系统选择器选定路径,并作为操作添加 */
  async function addPath(kind: ActionKind) {
    menuOpen = false;
    try {
      const t = await api.pickPathAction(todo.id, kind);
      if (t) store.replace(t);
    } catch (e) {
      store.showError(e);
    }
  }

  async function submitLink(e: SubmitEvent) {
    e.preventDefault();
    const v = linkUrl.trim();
    if (!v) return;
    try {
      store.replace(await api.addAction(todo.id, "openLink", v));
      addMode = null;
    } catch (err) {
      store.showError(err);
    }
  }

  async function submitReminder(e: SubmitEvent) {
    e.preventDefault();
    if (!reminderTime) return;
    try {
      store.replace(await api.addReminder(todo.id, reminderTime));
      addMode = null;
    } catch (err) {
      store.showError(err);
    }
  }

  // 展开详情时,粘贴剪贴板图片直接导入当前待办
  async function onPaste(e: ClipboardEvent) {
    const items = e.clipboardData?.items;
    if (!items) return;
    for (const it of items) {
      if (it.kind === "file" && it.type.startsWith("image/")) {
        e.preventDefault();
        try {
          await api.pasteImage(todo.id);
        } catch (err) {
          store.showError(err);
        }
        return;
      }
    }
  }

  // ---------- 行内操作 ----------

  async function openLink(actionId: string) {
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

<svelte:window onpaste={onPaste} />

<div class="detail">
  {#if editing}
    <div class="desc-row">
      <div class="grow">
        <textarea
          bind:value={desc}
          onblur={finishEdit}
          placeholder="输入描述…(失焦自动保存)"
        ></textarea>
      </div>
    </div>
  {:else if todo.description}
    <div class="desc-row">
      <div class="grow desc-text">{todo.description}</div>
      <button class="ghost" title="编辑描述" onclick={startEdit}>编辑</button>
    </div>
  {:else}
    <button class="ghost add-desc" onclick={startEdit}>＋ 添加描述</button>
  {/if}

  <div class="timestamps">
    <span>创建:{fmtTime(todo.createdAt)}</span>
    <span>最后编辑:{fmtTime(todo.lastEditedAt)}</span>
    {#if todo.checkedAt}<span>完成:{fmtTime(todo.checkedAt)}</span>{/if}
  </div>

  {#if todo.images.length > 0}
    <div>
      <h4>图片</h4>
      <div class="images">
        {#each todo.images as img (img.id)}
          <ImageThumb file={img.file} addedAt={img.addedAt} />
        {/each}
      </div>
    </div>
  {/if}

  {#if todo.actions.length > 0}
    <div>
      <h4>操作</h4>
      {#each todo.actions as a (a.id)}
        <div class="item-row">
          <span class="tag">{kindIcons[a.kind] ?? "•"} {kindLabels[a.kind] ?? a.kind}</span>
          <button class="grow link-text" title="点击运行" onclick={() => openLink(a.id)}>
            {a.value}
          </button>
          <button class="icon-btn" title="移除" onclick={() => removeAction(a.id)}>✕</button>
        </div>
      {/each}
    </div>
  {/if}

  {#if todo.reminders.length > 0}
    <div>
      <h4>提醒</h4>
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
    </div>
  {/if}

  <div class="add-bar">
    {#if addMode === null}
      <button class="btn small" onclick={() => (menuOpen = !menuOpen)}>＋ 添加</button>
      {#if menuOpen}
        <button class="btn small" onclick={addImage}>图片…</button>
        <button class="btn small" onclick={() => startAdd("link")}>链接</button>
        <button class="btn small" onclick={() => startAdd("reminder")}>提醒</button>
        <button class="btn small" title="添加后点击可打开该文件夹" onclick={() => addPath("openFolder")}>
          文件夹…
        </button>
        <button class="btn small" title="添加后点击可用默认程序打开该文件" onclick={() => addPath("openFile")}>
          文件…
        </button>
        <button class="btn small" title="添加后点击可在终端中打开该文件夹" onclick={() => addPath("openTerminal")}>
          终端…
        </button>
      {/if}
    {:else if addMode === "link"}
      <form class="inline-form" onsubmit={submitLink}>
        <input type="text" placeholder="https://… 或任意网址" bind:value={linkUrl} />
        <button class="btn small primary" type="submit">添加</button>
        <button class="btn small" type="button" onclick={() => (addMode = null)}>取消</button>
      </form>
    {:else}
      <form class="inline-form" onsubmit={submitReminder}>
        <input type="datetime-local" bind:value={reminderTime} />
        <button
          class="btn small"
          type="button"
          onclick={() =>
            (reminderTime = toLocalInputValue(new Date(Date.now() + 3600000)))}>一小时后</button
        >
        <button class="btn small primary" type="submit">添加</button>
        <button class="btn small" type="button" onclick={() => (addMode = null)}>取消</button>
      </form>
    {/if}
  </div>
</div>
