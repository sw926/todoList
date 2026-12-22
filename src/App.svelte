<script lang="ts">
  import { onMount } from "svelte";
  import { api } from "./lib/api";
  import { store } from "./lib/store.svelte";
  import { dayLabel } from "./lib/util";
  import PinnedBar from "./lib/components/PinnedBar.svelte";
  import TodoItem from "./lib/components/TodoItem.svelte";
  import ImageViewer from "./lib/components/ImageViewer.svelte";
  import SettingsModal from "./lib/components/SettingsModal.svelte";
  import type { Todo } from "./lib/types";

  let newTitle = $state("");

  // 主题:跟随持久化设置,写入 <html data-theme>,CSS 变量整套切换
  $effect(() => {
    document.documentElement.dataset.theme =
      store.data.settings.theme === "dark" ? "dark" : "light";
  });

  async function toggleTheme() {
    const next = store.data.settings.theme === "dark" ? "light" : "dark";
    try {
      store.data.settings = await api.updateSettings({ theme: next });
    } catch (e) {
      store.showError(e);
    }
  }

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
    return list;
  });

  type Group = { day: string; label: string; items: Todo[] };
  // 按天分组(天倒序,今天在最上);组内按 order 升序,勾选/隐藏不影响顺序
  const groups = $derived.by(() => {
    const byDay = new Map<string, Todo[]>();
    for (const t of shown) {
      const arr = byDay.get(t.sortDay) ?? [];
      arr.push(t);
      byDay.set(t.sortDay, arr);
    }
    const gs: Group[] = [];
    for (const [day, items] of byDay) {
      items.sort((a, b) => a.order - b.order);
      gs.push({ day, label: dayLabel(day), items });
    }
    gs.sort((a, b) => b.day.localeCompare(a.day));
    return gs;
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
      // 新建后直接展开详情,方便补充内容
      store.expandedId = todo.id;
    } catch (err) {
      store.showError(err);
    }
  }

  // ---------- 拖动排序(支持跨天) ----------

  let dragId = $state<string | null>(null);
  /** 落点:{day, index} = 插到该组 items[index] 之前;index=0 为组头,index=length 为组尾 */
  let dropTarget = $state<{ day: string; index: number } | null>(null);
  const canDrag = $derived(store.search.trim() === "");

  function itemDragStart(e: DragEvent, g: Group, i: number) {
    dragId = g.items[i].id;
    e.dataTransfer?.setData("text/plain", dragId);
    if (e.dataTransfer) e.dataTransfer.effectAllowed = "move";
  }

  function itemDragOver(e: DragEvent, g: Group, i: number) {
    if (!dragId) return;
    e.preventDefault();
    if (e.dataTransfer) e.dataTransfer.dropEffect = "move";
    const rect = (e.currentTarget as HTMLElement).getBoundingClientRect();
    const next = {
      day: g.day,
      index: e.clientY < rect.top + rect.height / 2 ? i : i + 1,
    };
    // 仅在落点真正变化时更新,避免 dragover 高频重渲染
    if (!dropTarget || dropTarget.day !== next.day || dropTarget.index !== next.index) {
      dropTarget = next;
    }
  }

  function headerDragOver(e: DragEvent, g: Group) {
    if (!dragId) return;
    e.preventDefault();
    if (e.dataTransfer) e.dataTransfer.dropEffect = "move";
    if (!dropTarget || dropTarget.day !== g.day || dropTarget.index !== 0) {
      dropTarget = { day: g.day, index: 0 };
    }
  }

  function listDragOver(e: DragEvent) {
    if (dragId) e.preventDefault();
  }

  async function performDrop() {
    const id = dragId;
    const target = dropTarget;
    dragId = null;
    dropTarget = null;
    if (!id || !target) return;
    const g = groups.find((x) => x.day === target.day);
    if (!g) return;
    let order: number;
    if (target.index <= 0) {
      order = (g.items[0]?.order ?? 0) - 1;
    } else if (target.index >= g.items.length) {
      order = (g.items[g.items.length - 1]?.order ?? 0) + 1;
    } else {
      order = (g.items[target.index - 1].order + g.items[target.index].order) / 2;
    }
    // 本地即时更新,后端落盘后由 store-changed 再对齐
    const local = store.data.todos.find((t) => t.id === id);
    if (local) {
      local.sortDay = target.day;
      local.order = order;
    }
    try {
      await api.reorderTodo(id, target.day, order);
    } catch (err) {
      store.showError(err);
    }
  }

  function dragEnd() {
    dragId = null;
    dropTarget = null;
  }

  onMount(() => {
    store.init();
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
    <button
      class="icon-btn"
      title={store.data.settings.theme === "dark" ? "切换到浅色主题" : "切换到深色主题"}
      onclick={toggleTheme}
    >
      {store.data.settings.theme === "dark" ? "☀" : "🌙"}
    </button>
    <button class="icon-btn" title="设置" onclick={() => (store.settingsOpen = true)}>⚙</button>
  </header>

  <PinnedBar />

  <form class="addbar" onsubmit={add}>
    <input placeholder="添加待办,回车确认…" bind:value={newTitle} />
    <button class="btn primary" type="submit">添加</button>
  </form>

  <main
    class="todo-list"
    ondragover={listDragOver}
    ondrop={(e) => {
      e.preventDefault();
      performDrop();
    }}
  >
    {#if !store.ready}
      <div class="empty">加载中…</div>
    {:else if groups.length === 0}
      <div class="empty">
        {store.tab === "hidden" ? "没有已隐藏的待办" : "没有待办,添加一个吧"}
      </div>
    {:else}
      {#each groups as g (g.day)}
        <div
          class={{ "day-sep": true, "drag-over": dropTarget?.day === g.day && dropTarget.index === 0 }}
          ondragover={(e) => headerDragOver(e, g)}
        >
          {g.label}<span class="day-count">{g.items.length} 项</span>
        </div>
        {#each g.items as todo, i (todo.id)}
          <TodoItem
            {todo}
            draggable={canDrag}
            dragging={dragId === todo.id}
            dropAbove={dropTarget?.day === g.day && dropTarget.index === i}
            dropBelow={dropTarget?.day === g.day &&
              dropTarget.index === i + 1 &&
              i === g.items.length - 1}
            ondragstart={(e) => itemDragStart(e, g, i)}
            ondragover={(e) => itemDragOver(e, g, i)}
            ondrop={(e) => {
              e.preventDefault();
              e.stopPropagation();
              performDrop();
            }}
            ondragend={dragEnd} />
        {/each}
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
