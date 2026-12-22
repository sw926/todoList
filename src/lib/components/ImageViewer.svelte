<script lang="ts">
  import { api } from "../api";
  import { store } from "../store.svelte";

  let src = $state("");

  $effect(() => {
    const file = store.viewer?.file;
    if (!file) return;
    src = "";
    api
      .getImageData(file)
      .then((d) => (src = d))
      .catch((e) => store.showError(e));
  });
</script>

<div
  class="overlay"
  onclick={() => (store.viewer = null)}
  role="button"
  tabindex="-1"
  title="点击任意处关闭,或按 Esc"
>
  <div class="modal" onclick={(e) => e.stopPropagation()} role="presentation">
    {#if src}
      <img class="full" {src} alt="待办图片" />
    {:else}
      <div class="empty">加载中…</div>
    {/if}
  </div>
</div>
