<script lang="ts">
  import { onMount } from "svelte";
  import { flip } from "svelte/animate";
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

  // ---------- 拖动排序(实时重排 + FLIP 让位动画,支持跨天) ----------
  //
  // 拖动经过条目时立即把拖动项移动到目标位置(仅本地数据),
  // keyed each + animate:flip 让其余项平滑让开;松手时持久化最终位置。

  let dragId = $state<string | null>(null);
  const canDrag = $derived(store.search.trim() === "");

  function itemDragStart(e: DragEvent, g: Group, i: number) {
    dragId = g.items[i].id;
    e.dataTransfer?.setData("text/plain", dragId);
    if (e.dataTransfer) e.dataTransfer.effectAllowed = "move";
  }

  /**
   * 把拖动项移动到 day 组的第 index 槽(index 基于排除自身后的顺序)。
   * 仅修改本地 sortDay/order;若位置未变化则跳过,避免 dragover 高频重排。
   */
  function moveLocal(id: string, day: string, index: number) {
    const g = groups.find((x) => x.day === day);
    if (!g) return;
    const others = g.items.filter((t) => t.id !== id);
    const clamped = Math.max(0, Math.min(index, others.length));
    let order: number;
    if (others.length === 0) order = 0;
    else if (clamped === 0) order = others[0].order - 1;
    else if (clamped === others.length) order = others[others.length - 1].order + 1;
    else order = (others[clamped - 1].order + others[clamped].order) / 2;
    const item = store.data.todos.find((t) => t.id === id);
    if (!item) return;
    if (item.sortDay === day && item.order === order) return;
    item.sortDay = day;
    item.order = order;
  }

  function itemDragOver(e: DragEvent, g: Group, i: number) {
    if (!dragId) return;
    e.preventDefault();
    if (e.dataTransfer) e.dataTransfer.dropEffect = "move";
    const target = g.items[i];
    if (target.id === dragId) return; // 悬在自身上,位置已正确
    const rect = (e.currentTarget as HTMLElement).getBoundingClientRect();
    const before = e.clientY < rect.top + rect.height / 2;
    // 条目 i 在「排除自身」数组中的下标:自身排在其前面时前移一位
    const selfIdx = g.items.findIndex((t) => t.id === dragId);
    const iEx = selfIdx !== -1 && selfIdx < i ? i - 1 : i;
    moveLocal(dragId, g.day, before ? iEx : iEx + 1);
  }

  function headerDragOver(e: DragEvent, g: Group) {
    if (!dragId) return;
    e.preventDefault();
    if (e.dataTransfer) e.dataTransfer.dropEffect = "move";
    moveLocal(dragId, g.day, 0);
  }

  function listDragOver(e: DragEvent) {
    if (dragId) e.preventDefault();
  }

  async function dragEnd() {
    const id = dragId;
    dragId = null;
    if (!id) return;
    const item = store.data.todos.find((t) => t.id === id);
    if (!item) return;
    try {
      await api.reorderTodo(item.id, item.sortDay, item.order);
    } catch (err) {
      store.showError(err);
    }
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
    ondrop={(e) => e.preventDefault()}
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
          class="day-sep"
          ondragover={(e) => headerDragOver(e, g)}
        >
          {g.label}<span class="day-count">{g.items.length} 项</span>
        </div>
        {#each g.items as todo, i (todo.id)}
          <div class="ti-wrap" animate:flip={{ duration: 180 }}>
            <TodoItem
              {todo}
              draggable={canDrag}
              dragging={dragId === todo.id}
              ondragstart={(e) => itemDragStart(e, g, i)}
              ondragover={(e) => itemDragOver(e, g, i)}
              ondragend={dragEnd} />
          </div>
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
