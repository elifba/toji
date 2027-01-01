<!-- Presents optional information through an icon or text trigger and a shared dismissible panel. -->

<script lang="ts">
  import Icon from "./Icon.svelte"
  let {
    title,
    details,
    fields,
    label,
    ariaLabel,
    tooltip,
    showIcon = false,
    onToggle,
  }: {
    title: string
    details?: string
    fields?: Record<string, string>
    label?: string
    ariaLabel?: string
    tooltip?: string
    showIcon?: boolean
    onToggle?: (open: boolean) => void
  } = $props()
  const names: Record<string, string> = {
    "dc:title": "Title",
    "dc:description": "Description",
    "dc:creator": "Author",
    "dc:rights": "Copyright",
    "dc:subject": "Subject",
    "dc:language": "Language",
    "pdf:producer": "Producer",
    "pdf:keywords": "Keywords",
    "xmp:creatortool": "Creator",
    "xmp:createdate": "Created",
    "xmp:modifydate": "Modified",
    "xmp:metadatadate": "Metadata date",
    "toji:coverpage": "Cover page",
  }
  function order(a: string, b: string) {
    if (a === "Filename" || b === "Filename") return Number(b === "Filename") - Number(a === "Filename")
    const left = a.toLowerCase(),
      right = b.toLowerCase()
    return left < right ? -1 : left > right ? 1 : a < b ? -1 : a > b ? 1 : 0
  }
  const key = $props.id()
</script>

{#if details?.trim() || (fields && Object.keys(fields).length)}
  <button
    type="button"
    class={[label ? "guidance-label" : "guidance-trigger", (!label || showIcon) && "icon-button"]}
    popovertarget={`${key}-details`}
    aria-label={ariaLabel || label || `Details for ${title}`}
    title={tooltip ?? `Details for ${title}`}
    >{#if !label || showIcon}<Icon name="info" />{/if}{#if label && showIcon}<span>{label}</span
      >{:else if label}{label}{/if}</button
  >
  <!-- Text clicks must not activate an enclosing disclosure; Close keeps its native action. -->
  <!-- svelte-ignore a11y_no_noninteractive_element_interactions, a11y_click_events_have_key_events -->
  <svelte:element
    this={fields ? "div" : "span"}
    role="region"
    id={`${key}-details`}
    class="guidance"
    popover="auto"
    tabindex="-1"
    aria-labelledby={`${key}-title`}
    onclick={(event: MouseEvent) => {
      if (!(event.target as Element).closest("button")) event.preventDefault()
    }}
    onbeforetoggle={(event: ToggleEvent) => {
      if (event.newState === "open") onToggle?.(true)
    }}
    ontoggle={(event: ToggleEvent & { currentTarget: HTMLElement }) => {
      if (event.newState === "open") {
        event.currentTarget.scrollTop = 0
        // The opening event can arrive after focus has entered a control.
        if (!event.currentTarget.contains(document.activeElement)) event.currentTarget.focus({ preventScroll: true })
      } else onToggle?.(false)
    }}
  >
    <span class="guidance-heading">
      <span id={`${key}-title`} role="heading" aria-level="3">{title}</span>
      <button
        type="button"
        class="icon-button"
        popovertarget={`${key}-details`}
        popovertargetaction="hide"
        aria-label="Close details"
        title="Close details"><Icon name="close" /></button
      >
    </span>
    {#if fields}
      <table aria-label={`${title} details`}>
        <tbody>
          {#each Object.keys(fields).sort(order) as field (field)}
            {@const keyName = field.toLowerCase()}
            <tr>
              <th scope="row">{Object.hasOwn(names, keyName) ? names[keyName] : field}</th>
              <td>{fields[field]}</td>
            </tr>
          {/each}
        </tbody>
      </table>
    {:else}<span class="guidance-text">{details}</span>{/if}
  </svelte:element>
{/if}
