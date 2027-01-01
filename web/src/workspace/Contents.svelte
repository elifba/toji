<!-- Builds Input Contents navigation from authored sections, virtual ranges, and named edge pages. -->

<script module lang="ts">
  import type { Outline } from "../model/outline.ts"
  type Entry = Outline & { key: string }
  type Branch = Pick<Entry, "key" | "title" | "page" | "end" | "synthetic"> & { children: Branch[] }
</script>

<script lang="ts">
  import { tick } from "svelte"
  import { edgeName, sectionsAt } from "../model/outline.ts"
  import Icon from "../ui/Icon.svelte"

  let {
    outline,
    source,
    position,
    name,
    pages,
    navigate,
    titleChoice = false,
    tocTitles = $bindable(false),
  }: {
    outline: readonly Outline[]
    source: string
    position: number
    name: (page: number) => string | undefined
    pages: readonly { name?: string }[]
    navigate: (position: number) => void
    titleChoice?: boolean
    tocTitles?: boolean
  } = $props()
  const id = $props.id()
  let panel: HTMLDivElement
  let opened = $state(false)
  let collapsed = $state(new Set<string>())
  const items = $derived(outline.map((entry, index) => ({ ...entry, key: `${source}:${index}` })))
  const edges = $derived.by((): Branch[] =>
    [...new Set([0, pages.length - 1])].flatMap((page) => {
      const title = edgeName(pages[page]?.name, page === 0 ? "first" : "last")
      return title && !items.some((item) => item.page === page)
        ? [{ key: `${source}:page:${page}`, title, page, end: page, children: [] }]
        : []
    }),
  )
  const branches = $derived.by(() => {
    if (!opened) return []
    const roots: Branch[] = [],
      stack: Branch[] = []
    for (const item of items) {
      const branch: Branch = {
        ...item,
        children: item.synthetic
          ? Array.from({ length: item.end - item.page + 1 }, (_, offset) => {
              const page = item.page + offset
              return { key: `${item.key}:page:${page}`, title: name(page) ?? item.title, page, end: page, children: [] }
            })
          : [],
      }
      while (stack.length > item.depth) stack.pop()
      if (stack.length) stack.at(-1)!.children.push(branch)
      else roots.push(branch)
      stack.push(branch)
    }
    return [...edges.filter((entry) => entry.page === 0), ...roots, ...edges.filter((entry) => entry.page !== 0)]
  })
  const current = $derived.by(() => {
    if (!opened) return undefined
    const edge = edges.find((entry) => entry.page === position)
    if (edge) return edge.key
    const leaf = sectionsAt(items, position)[0]
    if (!leaf) return
    const ancestors: Entry[] = []
    for (const item of items) {
      while (ancestors.length && ancestors.at(-1)!.depth >= item.depth) ancestors.pop()
      if (item === leaf)
        return (
          ancestors.find((entry) => collapsed.has(entry.key))?.key ??
          (item.synthetic && !collapsed.has(item.key) ? `${item.key}:page:${position}` : item.key)
        )
      ancestors.push(item)
    }
  })
  const parents = $derived(items.filter((item, index) => item.synthetic || items[index + 1]?.depth > item.depth))
  const canUnfold = $derived(parents.some((item) => collapsed.has(item.key)))
  function jump(page: number) {
    panel.hidePopover()
    navigate(page)
  }
  $effect(() => {
    if (!opened || !current) return
    void tick().then(() => panel.querySelector('[aria-current="location"]')?.scrollIntoView({ block: "nearest" }))
  })
</script>

<button
  type="button"
  class="icon-button"
  aria-label="Input contents"
  aria-expanded={opened}
  title="Contents"
  popovertarget={id}
  disabled={!items.length}
>
  <Icon name="toc" />
</button>
<div
  {id}
  bind:this={panel}
  class="contents"
  role="dialog"
  popover="auto"
  aria-label="Input contents"
  onbeforetoggle={(event) => {
    opened = event.newState === "open"
    if (opened) collapsed = new Set(parents.map((item) => item.key))
  }}
>
  <header>
    <strong>Contents</strong>
    {#if parents.length}
      <button
        type="button"
        class="contents-toggle"
        onclick={() => {
          collapsed = canUnfold ? new Set() : new Set(parents.map((item) => item.key))
        }}
      >
        {canUnfold ? "Unfold all" : "Fold all"}
      </button>
    {/if}
    <button type="button" class="icon-button" aria-label="Close contents" popovertarget={id} popovertargetaction="hide">
      <Icon name="close" />
    </button>
  </header>
  <nav aria-label="Input section navigation">
    {#if opened}{@render tree(branches)}{/if}
  </nav>
  {#if titleChoice}
    <footer>
      <label><input type="checkbox" bind:checked={tocTitles} />Use TOC titles</label>
    </footer>
  {/if}
</div>

{#snippet tree(nodes: Branch[])}
  <ul>
    {#each nodes as item (item.key)}
      <li>
        <div class="branch" class:parent={item.children.length > 0}>
          {#if item.children.length}
            <button
              type="button"
              class="disclosure icon-button"
              aria-label={`${collapsed.has(item.key) ? "Unfold" : "Fold"} ${item.title}`}
              aria-expanded={!collapsed.has(item.key)}
              onclick={() => {
                const next = new Set(collapsed)
                if (next.has(item.key)) next.delete(item.key)
                else next.add(item.key)
                collapsed = next
              }}
            >
              <Icon name="next" />
            </button>
          {:else}
            <span></span>
          {/if}
          <button
            type="button"
            class="destination"
            title={item.synthetic ? `Pages ${item.page + 1}–${item.end + 1}` : undefined}
            aria-label={item.synthetic ? `Pages ${item.page + 1}–${item.end + 1}` : undefined}
            class:current={item.page <= position && item.end >= position}
            aria-current={item.key === current ? "location" : undefined}
            onclick={() => jump(item.page)}
          >
            <span class:synthetic={item.synthetic}>{item.title}</span><span class="positions">{item.page + 1}</span>
          </button>
        </div>
        {#if item.children.length && !collapsed.has(item.key)}{@render tree(item.children)}{/if}
      </li>
    {/each}
  </ul>
{/snippet}
