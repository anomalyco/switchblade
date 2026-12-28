// The launcher on this page is the desktop app, compiled to WebAssembly and running on demo data.
// This feeds it input, keeps the tabs in step with it and opens the windows it asks for.
import { session, KEY, MOD } from './session.js'
import { painter, measure, width, height } from './paint.js'
import { desk } from './windows.js'

const app = document.querySelector('#app'), shots = app.querySelector('.shots')
const tabs = [...app.querySelectorAll('input[name=view]')]
const views = ['root', 'actions', 'clipboard', 'storage', 'weather', 'schedule']
const still = matchMedia('(prefers-reduced-motion: reduce)'), touch = matchMedia('(hover: none)')
const mac = /mac|iphone|ipad/i.test(navigator.userAgentData?.platform || navigator.platform)
const here = name => new URL(name, import.meta.url)

function stylesheet() {
  return new Promise((resolve, reject) => {
    const link = document.createElement('link')
    link.rel = 'stylesheet'
    link.href = here('app.css')
    link.onload = resolve
    link.onerror = () => reject(Error('Couldn’t load app.css'))
    document.head.append(link)
  })
}

/** Starts the launcher over the stills. `pressed` means the visitor asked for it. */
export async function boot({ pressed, lost }) {
  const root = document.createElement('div')
  root.className = 'live'
  const [source] = await Promise.all([
    fetch(here('switchblade.wasm')).then(r => {
      if (!r.ok) throw Error(`Couldn’t load the launcher (${r.status})`)
      return r.arrayBuffer()
    }),
    stylesheet(),
    // Text is measured before it is drawn, so the page's own face has to be here first.
    mac || document.fonts.load('400 16px Inter'),
  ])

  const field = document.createElement('input')
  Object.assign(field, { type: 'text', className: 'field', autocomplete: 'off', spellcheck: false, value: ' ' })
  field.setAttribute('autocapitalize', 'off')
  field.setAttribute('autocorrect', 'off')
  field.setAttribute('aria-label', 'Switchblade demo. Type to search, use the arrow keys to move and Return to choose.')
  const heard = document.createElement('p')
  heard.className = 'vh'
  heard.setAttribute('role', 'status')

  let dead = false, scheduled = false, seen = true, active = false, skipped = 0, scanning = false, awake = 0, timer = 0
  let view = 'root', menu = false, query = '', hover = null, spent = 0, turns = 0, quiet = still.matches
  const pen = await painter(root, () => fail(Error('The graphics device was lost')))
  const launched = []

  const wasm = await session(source, {
    measure,
    present(frame) { active = frame.active; skipped = 0; pen.draw(frame) },
    emit(kind, text) {
      if (kind === 'state') return follow(text)
      if (kind === 'toast') awake = performance.now() + 5000
      launched.push([kind, text])
    },
  })

  function fail(error) {
    if (dead) return
    dead = true
    console.error(error)
    root.remove()
    shots.classList.remove('live-on')
    lost(error)
  }

  function turn() {
    if (dead) return
    const began = performance.now()
    // The toast timer can take a turn that draws nothing. Only a run of those means motion is over.
    if (++skipped > 12) active = false
    try {
      wasm.step()
      while (launched.length) react(...launched.shift())
      if (wasm.pending) wasm.step()
    } catch (error) { return fail(error) }
    spent += performance.now() - began
    turns++
    if (active || scanning) request()
    else if (performance.now() < awake) { clearTimeout(timer); timer = setTimeout(turn, 120) }
  }
  function request() {
    if (scheduled || dead || !seen || document.hidden) return
    scheduled = true
    requestAnimationFrame(() => {
      scheduled = false
      if (!seen || document.hidden) return
      if (hover) { wasm.move(...hover); hover = null }
      if (active || scanning) wasm.tick()
      turn()
    })
  }
  // A key can start work that finishes on a timer, such as a quit, without asking for frames.
  const act = () => { awake = performance.now() + 5000; turn() }

  // Tabs and the launcher follow each other. `following` marks changes that came from the launcher,
  // and `typing` counts anything that should interrupt a demo mid-word.
  let following = false, typing = 0
  function follow(text) {
    const [mode, actions, scan, , typed] = text.split('\t')
    query = typed
    menu = actions === '1'
    if (mode === 'storage' && scanning !== (scan === '1')) heard.textContent = scanning ? 'Scan complete' : 'Scanning Home'
    scanning = scan === '1'
    view = mode === 'root' && menu ? 'actions' : mode
    const tab = tabs[Math.max(0, views.indexOf(view))]
    if (tab.checked) return
    following = true
    tab.checked = true
    tab.dispatchEvent(new Event('change', { bubbles: true }))
    following = false
  }
  function show(name) {
    typing++
    if (name !== 'actions') wasm.control({ op: 'mode', mode: name })
    else {
      wasm.control({ op: 'mode', mode: 'root' })
      wasm.key(107, MOD.cmd)
    }
    act()
  }
  tabs.forEach((tab, i) => tab.addEventListener('change', () => { if (!following && !dead) show(views[i]) }))

  const windows = desk({
    from: root,
    focus: () => { if (!touch.matches) field.focus({ preventScroll: true }) },
    quiet: () => quiet,
    touch: () => touch.matches,
    settings: {
      motion: { get: () => quiet, set(on) { quiet = on; wasm.settle(on); act() } },
      ink: { get: () => !document.documentElement.hasAttribute('data-dry'), set: on => document.documentElement.toggleAttribute('data-dry', !on) },
    },
    stats: () => ({ bytes: wasm.bytes, ms: spent / Math.max(1, turns), busy: spent, frames: wasm.frames }),
  })
  let copied = ''
  function react(kind, text) {
    if (kind === 'open') {
      // Files and links have nowhere to open.
      if (!windows.open(text)) copied = 'That one needs the real app'
    } else if (kind === 'join') windows.open('Call', text)
    else if (kind === 'quit') windows.close(text)
    else if (kind === 'copy') {
      copied = `Copied ${text.length > 28 ? 'to your clipboard' : text}`
      navigator.clipboard?.writeText(text).catch(() => {})
    } else if (kind === 'toast') {
      heard.textContent = text
      const hid = text.match(/^Hid (.+)$/), again = text.match(/^Restarting (.+)…$/)
      if (hid) windows.hide(hid[1])
      if (again) windows.restart(again[1])
      copied = ''
    } else if (kind === 'hidden') {
      // The desktop panel gets out of the way here. On the page it resets and stays.
      wasm.control({ op: 'show' })
      if (copied) wasm.control({ op: 'toast', message: copied })
      copied = ''
    }
  }

  const point = e => {
    const box = root.getBoundingClientRect()
    return [(e.clientX - box.left) * width / box.width, (e.clientY - box.top) * height / box.height]
  }
  root.addEventListener('pointermove', e => { if (e.pointerType !== 'touch') { hover = point(e); request() } })
  root.addEventListener('pointerleave', e => { if (e.pointerType !== 'touch') { hover = [-1, -1]; request() } })
  root.addEventListener('mousedown', e => e.preventDefault())
  const press = (e, keep) => {
    const at = point(e)
    typing++
    hover = null
    // A tap on a row shouldn't summon a phone's keyboard. A tap on the search field should.
    if (keep || at[1] < 50) field.focus({ preventScroll: true })
    wasm.move(...at)
    wasm.down(...at)
    wasm.up(...at)
    if (!keep) wasm.move(-1, -1)
    act()
  }
  root.addEventListener('pointerdown', e => { if (e.pointerType !== 'touch' && e.button === 0) press(e, true) })
  root.addEventListener('click', e => { if (e.pointerType === 'touch') press(e, false) })
  root.addEventListener('wheel', e => {
    // The page keeps its scroll until the launcher has been chosen, and gets it back at the end of a list.
    if (document.activeElement !== field || e.ctrlKey) return
    const unit = e.deltaMode === 1 ? 16 : 1, before = wasm.frames
    wasm.move(...point(e))
    wasm.step()
    const moved = wasm.frames
    wasm.scroll(-e.deltaX * unit, -e.deltaY * unit)
    turn()
    if (wasm.frames > moved || (active && wasm.frames > before)) e.preventDefault()
  }, { passive: false })

  // Reload, close and their like stay with the browser, unless the open menu names them.
  const commands = 'kacydou,', menuCommands = 'rhm'
  field.addEventListener('keydown', e => {
    if (e.isComposing) return
    const cmd = mac ? e.metaKey : e.ctrlKey, mods = (cmd && MOD.cmd) | (e.shiftKey && MOD.shift) | (e.altKey && MOD.alt)
    if (e.code === 'KeyT' && e.altKey && !cmd) { e.preventDefault(); windows.open('Terminal'); return }
    if (e.key === 'Tab') return
    if (e.key === 'Escape' && view === 'root' && !query) return field.blur()
    const code = KEY[e.key]
    if (code) {
      // Backspace edits through beforeinput, where phones report it too.
      if (code === KEY.Backspace && !cmd && !e.altKey) return
      e.preventDefault()
      wasm.key(code, mods)
      return act()
    }
    const letter = e.key.toLowerCase()
    if (cmd && letter.length === 1 && (commands.includes(letter) || (menu && menuCommands.includes(letter)))) {
      e.preventDefault()
      wasm.key(letter.codePointAt(0), mods)
      act()
    }
  })
  const say = text => { if (text) { wasm.type(text.replace(/[\r\n\t]+/g, ' ')); act() } }
  field.addEventListener('beforeinput', e => {
    if (e.isComposing) return
    e.preventDefault()
    if (e.inputType === 'insertText') say(e.data)
    else if (e.inputType.startsWith('insertFromPaste')) say(e.dataTransfer?.getData('text/plain') ?? e.data)
    else if (e.inputType === 'insertLineBreak') { wasm.key(KEY.Enter); act() }
    else if (e.inputType.startsWith('delete')) { wasm.key(KEY.Backspace); act() }
  })
  const reset = () => { field.value = ' '; field.setSelectionRange(1, 1) }
  field.addEventListener('compositionend', e => { say(e.data); reset() })
  field.addEventListener('focus', reset)

  // Try one of the answers further down the page.
  async function demo(text) {
    shots.scrollIntoView({ behavior: quiet ? 'auto' : 'smooth', block: 'center' })
    show('root')
    const mine = typing
    if (!touch.matches) field.focus({ preventScroll: true })
    if (quiet) return say(text)
    await new Promise(done => setTimeout(done, 420))
    for (const c of text) {
      if (mine !== typing) return
      say(c)
      await new Promise(done => setTimeout(done, 42))
    }
  }
  field.addEventListener('keydown', () => { typing++ })
  for (const dt of document.querySelectorAll('.asks dt')) {
    const button = document.createElement('button')
    button.type = 'button'
    button.className = 'ask'
    button.title = 'Try it in the launcher'
    button.textContent = dt.textContent
    button.addEventListener('click', () => demo(button.textContent))
    dt.replaceChildren(button)
  }

  const scan = document.createElement('button')
  scan.type = 'button'
  scan.className = 'again'
  scan.textContent = 'Scan again'
  scan.addEventListener('click', () => show('storage'))
  app.querySelector('p.s4').replaceChildren('See what fills your disk. Pick a folder to open it, and the center to go back. ', scan)

  new ResizeObserver(() => { if (pen.resize()) { active = true; request() } }).observe(root)
  new IntersectionObserver(([entry]) => {
    seen = entry.isIntersecting
    if (seen) { active = true; request() }
  }, { rootMargin: '80px' }).observe(shots)
  document.addEventListener('visibilitychange', () => { if (!document.hidden) { active = true; request() } })
  still.addEventListener('change', () => { quiet = still.matches; wasm.settle(quiet); act() })

  root.append(field, heard)
  shots.append(root)
  pen.resize()
  wasm.settle(quiet)
  const start = tabs.findIndex(tab => tab.checked)
  if (start > 0) show(views[start])
  else { wasm.tick(); turn() }
  if (dead) return
  // The stills give way in one frame, at the same size and in the same place.
  requestAnimationFrame(() => shots.classList.add('live-on'))
  if (pressed && !touch.matches) field.focus({ preventScroll: true })
}
