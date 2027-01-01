<!-- Renders the Input pane and owns its Grid, List, Page, and Style presentation. -->

<script lang="ts">
  import type { Snippet } from "svelte"
  import type { Source } from "../model/workspace.ts"
  import type { Interaction } from "../state/interaction.svelte.ts"
  import type { Output } from "../state/output.svelte.ts"
  import type { InputViews } from "../state/pane.svelte.ts"
  import type { Transfer } from "../state/transfer.svelte.ts"
  import type { Editing } from "../state/editing.svelte.ts"
  import type { Inspection, Magnification } from "../dom/viewport.ts"
  import type { TourStep } from "../state/pane.svelte.ts"
  import { destinations } from "../model/composition.ts"
  import { titlesOf } from "../model/outline.ts"
  import { sectionsOf, Sections } from "../model/sections.ts"
  import { retainFocus } from "../dom/drag.ts"
  import Feedback from "../ui/Feedback.svelte"
  import Icon from "../ui/Icon.svelte"
  import Contents from "./Contents.svelte"
  import Origin from "./Origin.svelte"
  import PageView from "./Page.svelte"
  import Peek from "./Peek.svelte"
  import type { Peeks } from "../dom/peeks.ts"
  import Pdf from "./Pdf.svelte"
  import Face from "./Face.svelte"
  import SectionPath from "./SectionPath.svelte"
  import PageControls from "./PageControls.svelte"
  import Toolbar from "./Toolbar.svelte"
  import Summary from "./Summary.svelte"
  import InputCollection from "./InputCollection.svelte"
  import InputSelection from "./InputSelection.svelte"

  let {
    key,
    compact,
    source,
    styleable,
    styling,
    input,
    viewInputPDF,
    view,
    output,
    editing,
    interaction,
    transfer,
    tour,
    opening,
    magnification,
    error,
    peeks,
  }: {
    key: string
    compact: boolean
    source?: Source
    styleable: boolean
    styling?: Snippet<[toolbarOnly?: boolean]>
    input: Snippet<[heading: string]>
    viewInputPDF: () => void
    view: InputViews
    output: Output
    editing: Editing
    interaction: Interaction
    transfer: Transfer
    tour?: TourStep
    opening: boolean
    magnification: Magnification
    error: (message: string) => void
    peeks: Peeks
  } = $props()

  const count = $derived(editing.selection.count)
  const draft = $derived(editing.selection.draft)
  const inputSelected = $derived(editing.selection.inputSelected)
  const inputPosition = $derived(view.position)
  const hasStyles = $derived(!!source && Object.keys(source.input.description.parameters).length > 0)
  const titleChoice = $derived(source ? titlesOf(source.input).choice : false)
  const outputPositions = $derived(destinations(output.pages, source?.id))
  const outline = $derived(view.current.grouped ? source?.input.outline : undefined)
  const folds = $derived(view.current.folds)
  const tree = $derived(sectionsOf(outline))
  const inputSections = $derived(new Sections(tree, count, folds))
  const inputSectionState = $derived(view.sectionView ? inputSections.state() : "none")
  const inputInspection: Inspection | undefined = $derived(
    source
      ? {
          kind: "pdf",
          pdf: source.input.pdf,
          page: inputPosition,
          size: source.input.sizes[inputPosition],
        }
      : undefined,
  )

  function inputName(page: number) {
    return source ? titlesOf(source.input).at(page, view.current.tocTitles).name : undefined
  }
</script>

{#snippet inputPageHeading(fitWidth: () => void)}
  <span class="page-number">
    {@render inputOrigin(inputPosition, `${key}-input-counter`, count)}
  </span>
  <button
    type="button"
    class="page-grip"
    aria-label={`Select or drag Input page ${inputPosition + 1} to Output`}
    aria-pressed={inputSelected.has(inputPosition)}
    title="Select or unselect this page."
    draggable="true"
    onmousedown={retainFocus}
    onclick={(event) => {
      editing.selection.toggle(inputPosition, event.shiftKey)
      interaction.focusPage(event.currentTarget)
    }}
    onpointerup={(event) => {
      const control = event.currentTarget
      const shiftKey = event.shiftKey
      transfer.tap(event, () => {
        editing.selection.toggle(inputPosition, shiftKey)
        interaction.focusPage(control)
      })
    }}
    ondragstart={(event) => editing.start(event, editing.inputPayload(inputPosition))}
    onpointerdown={(event) => transfer.press(event, editing.inputPayload(inputPosition))}
    ondragend={() => transfer.end()}
  >
    <Icon name="reorder" />
  </button>
  <PageControls
    pane="Input"
    zoom={view.current.zoom}
    onZoomBy={(offset) => interaction.zoomBy("Input", offset)}
    onResetZoom={() => interaction.setZoom("Input", 100)}
    onFitWidth={fitWidth}
  />
  <Face index={inputPosition} />
{/snippet}

{#snippet inputPageActions(page: number = inputPosition, end = page + 1)}
  <button
    type="button"
    class="icon-button"
    aria-label={end > page + 1
      ? `Add Input section pages ${page + 1}–${end} to Output`
      : `Add Input page ${page + 1} to Output`}
    title={end > page + 1 ? "Add section to Output" : "Add one copy"}
    onclick={(event) => {
      event.currentTarget.closest<HTMLElement>("[popover]")?.hidePopover()
      if (editing.commandInput(editing.inputRange(page, end), undefined, false)) {
        view.set({ position: page })
        interaction.focusPage(event.currentTarget)
      }
    }}
  >
    <Icon name="add" />
  </button>
{/snippet}

{#snippet inputOrigin(page: number, detail: string, total?: number)}
  {#if source}
    <Origin
      id={detail}
      pane="Input"
      number={page + 1}
      count={total}
      identity={{ source, page, tocTitles: view.current.tocTitles, destinations: outputPositions.get(page) }}
      mode={view.active === "list" ? "list" : "normal"}
      bind:opened={editing.originOpen}
    >
      {#snippet navigation()}
        {#if view.current.grouped && view.sectionView}
          {@const paths = titlesOf(source.input)
            .at(page)
            .headings.map(({ keys }) => view.sectionView?.paths(page, keys) ?? [])}
          {#if paths.some((path) => path.length)}
            <div class="page-detail-navigation">
              <SectionPath
                id={`${detail}-jump`}
                pane="Input"
                {paths}
                jump={(sectionId) => {
                  editing.originOpen = undefined
                  void view.sectionView?.revealSection(sectionId)
                }}
              />
            </div>
          {/if}
        {/if}
      {/snippet}
    </Origin>
  {/if}
{/snippet}

{#snippet inputPeek(page: number)}
  {#if source}
    <Peek
      id={`${key}-peek-input-${page}`}
      pane="Input"
      number={page + 1}
      name={inputName(page)}
      size={source.input.sizes[page]}
      enabled={!transfer.value && !editing.originOpen}
      owner={peeks}
      open={(event) => {
        view.set({ position: page })
        void interaction.toggleView("Input", event)
      }}
    >
      <Pdf
        pdf={source.input.pdf}
        {page}
        pageNumber={page + 1}
        preview={source.input.description.pages[page]?.preview}
        size={source.input.sizes[page]}
        thumbnail
        {error}
      />
    </Peek>
  {/if}
{/snippet}

{#if source}
  <section
    class="selection-panel"
    data-warning={(transfer.warning &&
      transfer.touching &&
      transfer.value?.kind === "source" &&
      interaction.activeView === "input") ||
      undefined}
    aria-labelledby={`${key}-${compact ? "input-switch" : "selection"}`}
  >
    {#if !compact}
      <div class="section-heading input-heading" data-tour-target="input" data-tour-active={tour === "input"}>
        {@render input(`${key}-selection`)}
        <div class="input-preview-tools output-actions">
          <Summary id={`${key}-input-summary`} pane="Input" pages={count} className="input-state" />
          <button
            type="button"
            class="icon-button view-action"
            aria-label="View Input PDF"
            title="View Input PDF"
            onclick={viewInputPDF}
          >
            <Icon name="eye" />
          </button>
        </div>
      </div>
    {/if}

    <Toolbar
      {key}
      pane="Input"
      active={view.active}
      panelId={`${key}-source-panel`}
      className="source-tabs"
      anchorName="--input-pane"
      {tour}
      sectionState={inputSectionState}
      hasSections={!!source.input.outline?.length}
      grouped={view.current.grouped}
      showJump={view.active !== "style"}
      {count}
      position={inputPosition}
      labels={source.input.labels}
      onTab={(tab) => interaction.inputTab(tab)}
      onTabKey={(event) => interaction.tabKey(event)}
      onToggleSections={() => view.sectionView?.toggleSections()}
      onToggleGrouped={() => {
        view.set({ grouped: !view.current.grouped })
        void view.reveal()
      }}
      onJump={(position, event) => void view.goTo(position, event)}
    >
      {#snippet extraTab()}
        {#if hasStyles}
          <button
            type="button"
            id={`${key}-style`}
            role="tab"
            aria-label="Style"
            data-modified={!!(Object.keys(source.overrides).length || Object.keys(source.drafts).length) || undefined}
            aria-selected={view.active === "style"}
            aria-controls={`${key}-source-panel`}
            tabindex={view.active === "style" ? 0 : -1}
            onkeydown={interaction.tabKey}
            onclick={() => interaction.inputTab("style")}
            disabled={!styleable}
            aria-describedby={!styleable ? `${key}-style-unavailable` : undefined}
            title={styleable
              ? Object.keys(source.overrides).length || Object.keys(source.drafts).length
                ? "Style · Modified"
                : "Style"
              : "Style unavailable. Add applicable pages from this Input to Output to use Style."}
            data-tour-tab="style"
            data-tour-active={tour === "style"}
          >
            <Icon name={styleable ? "style" : "style-off"} /><span>Style</span>
          </button>
        {/if}
      {/snippet}
      {#snippet extraTools()}
        {#if view.active === "style" && styling}{@render styling(true)}{/if}
        {#if source.input.outline?.length}
          <Contents
            outline={source.input.outline}
            source={source.id}
            position={inputPosition}
            name={inputName}
            pages={source.input.description.pages}
            {titleChoice}
            bind:tocTitles={() => view.current.tocTitles, (tocTitles) => view.set({ tocTitles })}
            navigate={async (position) => {
              view.set({ position, offset: position })
              if (view.active === "list") await view.list?.revealPage(position)
              void view.reveal(undefined, true)
            }}
          />
        {/if}
      {/snippet}
    </Toolbar>

    <div
      class="input-panel"
      bind:this={view.panel}
      id={`${key}-source-panel`}
      role="tabpanel"
      data-tour-target={view.active === "style" ? "style" : `input-${view.active}`}
      data-tour-active={tour === "style" || tour?.startsWith("input-")}
      aria-labelledby={`${key}-${view.active}`}
    >
      {#if view.active === "style" && styling}
        <div class="page-content">
          {@render styling()}
        </div>
      {:else}
        <InputSelection {key} {view} {editing} {interaction} {transfer} {hasStyles} {styleable} />
        <div class="page-content">
          {#if transfer.warning && transfer.touching && transfer.value?.kind === "source" && interaction.activeView === "input"}
            <Feedback
              header
              kind="notice"
              text="Move to Output."
              details="Drag onto the Output tab to place the selected pages in Output."
            />
          {/if}
          {#if view.active === "page"}
            {#key source.id}
              <PageView
                pane="Input"
                bind:this={view.page}
                {count}
                sheet={inputInspection}
                name={inputName(inputPosition)}
                bind:headingHeight={() => view.headingHeight, (height) => (view.headingHeight = height)}
                bind:controls={() => view.controls, (controls) => (view.controls = controls)}
                initialize={!opening && !view.current.pageInitialized ? (zoom) => view.setZoom(zoom) : undefined}
                bind:position={() => view.current.position, (position) => view.set({ position, alignment: undefined })}
                bind:zoom={() => view.current.zoom, (zoom) => view.setZoom(zoom)}
                bind:region={() => view.current.region, (region) => view.set({ region, alignment: undefined })}
                alignment={view.current.alignment}
                heading={inputPageHeading}
                actions={!draft.pages.length ? inputPageActions : undefined}
                grid={(event) => void interaction.toggleView("Input", event)}
                selected={inputSelected.has(inputPosition)}
                {error}
                {magnification}
              />
            {/key}
          {:else}
            <InputCollection
              {key}
              {source}
              {view}
              {editing}
              {interaction}
              {transfer}
              {inputSections}
              {outputPositions}
              {inputName}
              {magnification}
              {error}
              origin={inputOrigin}
              peek={inputPeek}
              actions={inputPageActions}
            />
          {/if}
        </div>
      {/if}
    </div>
  </section>
{/if}
