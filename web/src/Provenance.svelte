<!-- Identifies a workspace Input with a stable, theme-aware source color. -->

<script module lang="ts">
  const hues = [244.6048, 57.2598, 182.1362, 304.2437, 6.0676, 109.7692]
  function hue(index: number): number {
    while (hues.length <= index) {
      const sorted = hues.toSorted((a, b) => a - b)
      let gap = 0,
        start = 0
      for (let i = 0; i < sorted.length; i++) {
        const end = i + 1 < sorted.length ? sorted[i + 1] : sorted[0] + 360
        if (end - sorted[i] > gap) {
          gap = end - sorted[i]
          start = sorted[i]
        }
      }
      hues.push((start + gap / 2) % 360)
    }
    return hues[index]
  }
</script>

<script lang="ts">
  let { number, title, id }: { number: number; title: string; id?: string } = $props()
  const color = $derived(
    number <= 6
      ? `var(--source-${number - 1})`
      : `light-dark(oklch(55% 0.13 ${hue(number - 1)}), oklch(76% 0.13 ${hue(number - 1)}))`,
  )
</script>

<span
  class="provenance"
  {id}
  data-provenance={number}
  role="img"
  aria-label={`Input ${number}: ${title}`}
  {title}
  style:--source-color={color}><i aria-hidden="true"></i></span
>
