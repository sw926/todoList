<script lang="ts">
  import type { Todo } from "../types";
  import { api } from "../api";
  import { store } from "../store.svelte";
  import { fmtTime } from "../util";
  import DetailPanel from "./DetailPanel.svelte";

  let {
    todo,
    draggable = false,
    dragging = false,
    dropAbove = false,
    dropBelow = false,
    ondragstart,
    ondragover,
    ondrop,
    ondragend,
  }: {
    todo: Todo;
    draggable?: boolean;
    dragging?: boolean;
    dropAbove?: boolean;
    dropBelow?: boolean;
    ondragstart?: (e: DragEvent) => void;
    ondragover?: (e: DragEvent) => void;
    ondrop?: (e: DragEvent) => void;
    ondragend?: (e: DragEvent) => void;
  } = $props();

  const expanded = $derived(store.expandedId === todo.id);
  const hasPinned = $derived(todo.reminders.some((r) => r.pinned));

  async function toggleCheck() {
    try {
      store.replace(await api.setChecked(todo.id, !todo.checked));
    } catch (e) {
      store.showError(e);
    }
  }

  async function setHidden(h: boolean) {
    try {
      store.replace(await api.setHidden(todo.id, h));
      if (h) store.expandedId = null;
    } catch (e) {
      store.showError(e);
    }
  }
</script>

<section
  class={{
    "todo-item": true,
    checked: todo.checked,
    dragging,
    "drop-above": dropAbove,
    "drop-below": dropBelow,
  }}
  id="todo-{todo.id}"
  {draggable}
  {ondragstart}
  {ondragover}
  {ondrop}
  {ondragend}
>
  <div class="row">
    <button
      class={{ checkbox: true, done: todo.checked }}
      aria-label={todo.checked ? "取消完成" : "标记完成"}
      title={todo.checked ? `完成于 ${fmtTime(todo.checkedAt)}` : "标记完成"}
      onclick={toggleCheck}></button>
    <button class="title-wrap" onclick={() => (store.expandedId = expanded ? null : todo.id)}>
      <span class="title">{todo.title}</span>
      {#if todo.description}
        <span class="desc-preview">{todo.description}</span>
      {/if}
      <span class="meta">
        创建 {fmtTime(todo.createdAt)} · 编辑 {fmtTime(todo.lastEditedAt)}{todo.checkedAt
          ? ` · 完成 ${fmtTime(todo.checkedAt)}`
          : ""}
      </span>
    </button>
    {#if hasPinned}<span class="pin-badge">置顶提醒</span>{/if}
    <div class="ops">
      {#if todo.checked && !todo.hidden}
        <button class="ghost" title="从主列表隐藏(可在「已隐藏」中恢复)" onclick={() => setHidden(true)}>
          隐藏
        </button>
      {:else if todo.hidden}
        <button class="ghost" title="恢复到主列表" onclick={() => setHidden(false)}>
          取消隐藏
        </button>
      {/if}
      <button
        class="chev"
        aria-label={expanded ? "收起详情" : "展开详情"}
        onclick={() => (store.expandedId = expanded ? null : todo.id)}
      >
        {expanded ? "▾" : "▸"}
      </button>
    </div>
  </div>
  {#if expanded}
    <DetailPanel {todo} />
  {/if}
</section>
