<script lang="ts">
  import { api } from "../api";
  import { store } from "../store.svelte";
  import { fmtTime } from "../util";

  let { file, addedAt }: { file: string; addedAt: string } = $props();
  let src = $state("");

  $effect(() => {
    api
      .getImageData(file)
      .then((d) => (src = d))
      .catch((e) => store.showError(e));
  });
</script>

<button
  class="thumb"
  title={`添加于 ${fmtTime(addedAt)},点击放大`}
  onclick={() => (store.viewer = { file })}
>
  {#if src}
    <img {src} alt="待办图片" />
  {:else}
    <span class="hint">…</span>
  {/if}
</button>
