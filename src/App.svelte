<script lang="ts">
  import { onMount } from "svelte";
  import { getCurrentWebview } from "@tauri-apps/api/webview";
  import { api } from "./lib/api";
  import { store } from "./lib/store.svelte";
  import PinnedBar from "./lib/components/PinnedBar.svelte";
  import TodoItem from "./lib/components/TodoItem.svelte";
  import ImageViewer from "./lib/components/ImageViewer.svelte";
  import SettingsModal from "./lib/components/SettingsModal.svelte";

  let newTitle = $state("");

  const shown = $derived.by(() => {
    let list = store.data.todos.filter((t) =>
      store.tab === "hidden" ? t.hidden : !t.hidden,
    );
    const q = store.search.trim().toLowerCase();
    if (q) {
      list = list.filter(
        (t) =>
          t.title.toLowerCase().includes(q) ||
          t.description.toLowerCase().includes(q),
      );
    }
    const copy = [...list];
    copy.sort((a, b) =>
      store.tab === "active"
        ? Number(a.checked) - Number(b.checked) || b.createdAt.localeCompare(a.createdAt)
        : b.createdAt.localeCompare(a.createdAt),
    );
    return copy;
  });

  const activeCount = $derived(
    store.data.todos.filter((t) => !t.checked && !t.hidden).length,
  );
  const hiddenCount = $derived(store.data.todos.filter((t) => t.hidden).length);

  async function add(e: SubmitEvent) {
    e.preventDefault();
    const title = newTitle.trim();
    if (!title) return;
    newTitle = "";
    try {
      const todo = await api.addTodo(title);
      store.add(todo);
      // 新建后直接展开详情,方便补充描述/提醒
      store.expandedId = todo.id;
    } catch (err) {
      store.showError(err);
    }
  }

  onMount(() => {
    store.init();
    // 拖拽图片文件到窗口 → 导入到当前展开的详情(手风琴保证只有一个展开)
    getCurrentWebview().onDragDropEvent(async (ev) => {
      if (ev.payload.type === "drop" && store.expandedId) {
        for (const p of ev.payload.paths) {
          try {
            await api.importImage(store.expandedId, p);
          } catch (err) {
            store.showError(err);
          }
        }
      }
    });
  });
</script>

<svelte:window
  onkeydown={(e) => {
    if (e.key === "Escape") {
      store.viewer = null;
      store.settingsOpen = false;
    }
  }}
/>

<div class="app">
  <header>
    <div class="brand">Todo2<span class="count">{activeCount} 项进行中</span></div>
    <nav>
      <button
        class={{ active: store.tab === "active" }}
        onclick={() => (store.tab = "active")}>待办</button
      >
      <button
        class={{ active: store.tab === "hidden" }}
        onclick={() => (store.tab = "hidden")}>已隐藏 {hiddenCount}</button
      >
    </nav>
    <input
      class="search"
      placeholder="搜索待办…"
      bind:value={store.search}
    />
    <button class="icon-btn" title="设置" onclick={() => (store.settingsOpen = true)}>⚙</button>
  </header>

  <PinnedBar />

  <form class="addbar" onsubmit={add}>
    <input placeholder="添加待办,回车确认…" bind:value={newTitle} />
    <button class="btn primary" type="submit">添加</button>
  </form>

  <main class="todo-list">
    {#if !store.ready}
      <div class="empty">加载中…</div>
    {:else if shown.length === 0}
      <div class="empty">
        {store.tab === "hidden" ? "没有已隐藏的待办" : "没有待办,添加一个吧"}
      </div>
    {:else}
      {#each shown as todo (todo.id)}
        <TodoItem {todo} />
      {/each}
    {/if}
  </main>
</div>

{#if store.settingsOpen}
  <SettingsModal />
{/if}

{#if store.viewer}
  <ImageViewer />
{/if}

{#if store.err}
  <div class="err-toast">{store.err}</div>
{/if}
