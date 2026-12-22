<script lang="ts">
  import { api } from "../api";
  import { store } from "../store.svelte";
  import { fmtTime } from "../util";

  const pinned = $derived(
    store.data.todos.flatMap((todo) =>
      todo.reminders
        .filter((r) => r.pinned)
        .map((r) => ({ todo, reminder: r })),
    ),
  );

  async function close(todoId: string, reminderId: string) {
    try {
      store.replace(await api.dismissPin(todoId, reminderId));
    } catch (e) {
      store.showError(e);
    }
  }
</script>

{#if pinned.length > 0}
  <div class="pinned-bar">
    {#each pinned as { todo, reminder } (reminder.id)}
      <div
        class="pin-card"
        role="button"
        tabindex="0"
        onclick={() => store.locate(todo.id)}
        onkeydown={(e) => e.key === "Enter" && store.locate(todo.id)}
      >
        <div class="pin-title">⏰ {todo.title}</div>
        <div class="pin-time">
          提醒 {fmtTime(reminder.time)} · 已触发 {fmtTime(reminder.firedAt)}
        </div>
        <button
          class="pin-close"
          title="关闭置顶(保留提醒历史)"
          onclick={(e) => {
            e.stopPropagation();
            close(todo.id, reminder.id);
          }}>✕</button
        >
      </div>
    {/each}
  </div>
{/if}
