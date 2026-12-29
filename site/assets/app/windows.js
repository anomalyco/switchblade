// Small windows for the apps the launcher opens. They float over the page and belong to it.
const el = (tag, props = {}, ...children) => {
  const node = Object.assign(document.createElement(tag), props)
  node.append(...children)
  return node
}
const svg = markup => new DOMParser().parseFromString(`<svg xmlns="http://www.w3.org/2000/svg" ${markup}</svg>`, 'image/svg+xml').documentElement
const every = (ms, run) => { run(); const id = setInterval(run, ms); return () => clearInterval(id) }
const pad = n => String(n).padStart(2, '0')

function notes() {
  const text = el('textarea', { className: 'notes', spellcheck: false, value: 'Things to sharpen: pencils, chives, this sentence.\nThings to leave alone: the dock.' })
  text.setAttribute('aria-label', 'Note')
  return { body: text, focus: text }
}

function terminal({ close }) {
  const out = el('pre'), input = el('input', { type: 'text', autocomplete: 'off', spellcheck: false })
  input.setAttribute('aria-label', 'Command')
  input.setAttribute('autocapitalize', 'off')
  const form = el('form', {}, el('span', { textContent: '~ %' }), input), body = el('div', { className: 'term' }, out, form)
  const files = ['Desktop', 'Documents', 'Downloads', 'Library', 'Movies', 'Music', 'Pictures', 'Projects', 'Archive.zip']
  const started = new Date(), past = []
  let at = 0
  const run = line => {
    const [name, ...rest] = line.trim().split(/\s+/), said = rest.join(' ')
    switch (name) {
      case '': return ''
      case 'help': return 'cat  clear  date  echo  exit  help  ls  pwd  switchblade  whoami'
      case 'ls': return files.join('  ')
      case 'pwd': return '/Users/you'
      case 'whoami': return 'you, presumably'
      case 'date': return new Date().toString().replace(/ \(.+\)$/, '')
      case 'echo': return said.replace(/^(["'])(.*)\1$/, '$2')
      case 'clear': out.replaceChildren(); return null
      case 'exit': close(); return null
      case 'cat': return said ? `cat: ${said}: it’s a demo, not a disk` : 'Meow.'
      case 'sudo': return 'You already have all the power this page can give.'
      case 'rm': return 'rm: nothing here is yours to delete'
      case 'cd': return said ? `cd: ${said}: you’re fine where you are` : ''
      case 'switchblade': return /^(--version|-v)$/.test(said) ? 'switchblade 0.1.0 (web)' : 'It’s the window behind this one. Try switchblade --version.'
      default: return `zsh: command not found: ${name}`
    }
  }
  const print = text => out.append(`${text}\n`)
  print(`Last login: ${started.toDateString()} ${pad(started.getHours())}:${pad(started.getMinutes())}. Type help.`)
  form.addEventListener('submit', e => {
    e.preventDefault()
    const line = input.value
    if (line.trim()) past.push(line)
    at = past.length
    out.append(el('span', { textContent: '~ % ' }), `${line}\n`)
    const said = run(line)
    if (said) print(said)
    input.value = ''
    body.scrollTop = body.scrollHeight
  })
  input.addEventListener('keydown', e => {
    const step = { ArrowUp: -1, ArrowDown: 1 }[e.key]
    if (!step) return
    e.preventDefault()
    at = Math.min(past.length, Math.max(0, at + step))
    input.value = past[at] ?? ''
  })
  body.addEventListener('click', () => { if (!getSelection().toString()) input.focus({ preventScroll: true }) })
  return { body, focus: input }
}

function calculator() {
  const out = el('output', { textContent: '0' }), keys = el('div'), body = el('div', { className: 'calc', tabIndex: -1 }, out, keys)
  let shown = '0', held = null, sign = null, fresh = true
  const math = { '+': (a, b) => a + b, '−': (a, b) => a - b, '×': (a, b) => a * b, '÷': (a, b) => a / b }
  const write = value => {
    shown = String(value)
    const n = Number(shown)
    out.textContent = !Number.isFinite(n) ? 'Not a number' : shown.length > 10 ? String(+n.toPrecision(8)) : shown.replace('-', '−')
    out.style.fontSize = out.textContent.length > 8 ? '26px' : ''
  }
  const settle = () => { if (sign && held !== null) write(+math[sign](held, Number(shown)).toPrecision(12)) }
  const press = key => {
    if (/[\d.]/.test(key)) {
      if (fresh) { shown = key === '.' ? '0' : ''; fresh = false }
      if (key === '.' && shown.includes('.')) return
      if (shown.replace(/\D/g, '').length < 12) write(shown === '0' && key !== '.' ? key : shown + key)
    } else if (math[key]) {
      if (!fresh) settle()
      held = Number(shown); sign = key; fresh = true
    } else if (key === '=') { settle(); held = sign = null; fresh = true }
    else if (key === 'C') { held = sign = null; fresh = true; write(0) }
    else if (key === '±') write(-Number(shown))
    else if (key === '%') { write(Number(shown) / 100); fresh = true }
    for (const b of keys.children) b.classList.toggle('on', fresh && b.textContent === sign)
  }
  const names = { C: 'Clear', '±': 'Change sign', '÷': 'Divide', '×': 'Multiply', '−': 'Subtract', '+': 'Add', '=': 'Equals' }
  for (const key of ['C', '±', '%', '÷', '7', '8', '9', '×', '4', '5', '6', '−', '1', '2', '3', '+', '0', '.', '=']) {
    const button = el('button', { type: 'button', textContent: key, className: /[÷×−+=]/.test(key) ? 'op' : key === '0' ? 'wide' : '' })
    if (names[key]) button.setAttribute('aria-label', names[key])
    button.addEventListener('click', () => press(key))
    keys.append(button)
  }
  body.addEventListener('keydown', e => {
    if (e.metaKey || e.ctrlKey || e.altKey) return
    const key = { '/': '÷', '*': '×', '-': '−', Enter: '=', Backspace: 'C', c: 'C' }[e.key] ?? e.key
    if (key === '=' && e.key === 'Enter' && e.target !== body) return
    if (!/^[\d.%=C÷×−+]$/.test(key)) return
    e.preventDefault()
    press(key)
  })
  return { body, focus: body }
}

function clock() {
  const ticks = [...Array(12)].map((_, i) => `<path d="M0 -44V${i % 3 ? -40 : -37}" stroke="${i % 3 ? '#77777C' : '#D6D7DA'}" transform="rotate(${i * 30})"/>`).join('')
  const face = svg(`viewBox="-50 -50 100 100" stroke-linecap="round" stroke-width="2" aria-hidden="true"><circle r="49" fill="rgba(0,0,0,.28)"/>${ticks}<path d="M0 4V-23" stroke="#F1F2F4" stroke-width="3.4"/><path d="M0 4V-34" stroke="#F1F2F4" stroke-width="2.4"/><path d="M0 9V-38" stroke="#FC9382" stroke-width="1.2"/><circle r="2.2" fill="#FC9382"/>`)
  const time = el('p'), zone = el('small', { textContent: Intl.DateTimeFormat().resolvedOptions().timeZone.split('/').pop().replaceAll('_', ' ') })
  const hands = [...face.querySelectorAll('path')].slice(-3)
  const start = () => every(1000, () => {
    const now = new Date(), s = now.getSeconds(), m = now.getMinutes() + s / 60, h = now.getHours() % 12 + m / 60
    ;[h * 30, m * 6, s * 6].forEach((turn, i) => hands[i].setAttribute('transform', `rotate(${turn})`))
    time.textContent = now.toLocaleTimeString()
  })
  return { body: el('div', { className: 'dial' }, face, el('div', {}, time, zone)), start }
}

function monitor({ stats }) {
  const canvas = el('canvas'), c = canvas.getContext('2d'), list = el('dl')
  const rows = ['Launcher', 'Memory', 'One turn', 'Frames drawn'].map(name => {
    const value = el('dd')
    list.append(el('dt', { textContent: name }), value)
    return value
  })
  canvas.setAttribute('role', 'img')
  canvas.setAttribute('aria-label', 'Launcher CPU over the last minute')
  const history = Array(60).fill(0)
  let last = null
  const start = () => {
    last = null
    return every(1000, () => {
      const now = performance.now(), s = stats()
      const load = last ? Math.min(100, Math.max(0, (s.busy - last.busy) / (now - last.now) * 100)) : 0
      last = { busy: s.busy, now }
      history.push(load)
      history.shift()
      rows[0].textContent = `${load.toFixed(1)}% CPU`
      rows[1].textContent = `${(s.bytes / 1048576).toFixed(1)} MB`
      rows[2].textContent = `${s.ms.toFixed(2)} ms`
      rows[3].textContent = s.frames.toLocaleString()
      const k = devicePixelRatio || 1, w = 280, h = 74
      canvas.width = w * k
      canvas.height = h * k
      c.scale(k, k)
      const top = Math.max(10, ...history) * 1.15
      c.beginPath()
      history.forEach((v, i) => c.lineTo(i * w / 59, h - 4 - v / top * (h - 12)))
      c.strokeStyle = '#5BE08A'
      c.lineWidth = 1.6
      c.lineJoin = 'round'
      c.stroke()
      c.lineTo(w, h)
      c.lineTo(0, h)
      c.fillStyle = 'rgba(91,224,138,.14)'
      c.fill()
    })
  }
  return { body: el('div', { className: 'load' }, canvas, list), start }
}

function calendar() {
  const today = new Date(), title = el('strong'), days = el('ol')
  let at = new Date(today.getFullYear(), today.getMonth(), 1)
  const draw = () => {
    title.textContent = at.toLocaleDateString(undefined, { month: 'long', year: 'numeric' })
    const blank = at.getDay(), count = new Date(at.getFullYear(), at.getMonth() + 1, 0).getDate()
    days.replaceChildren(
      ...'SMTWTFS'.split('').map(d => el('li', { className: 'day', textContent: d })),
      ...Array.from({ length: blank }, () => el('li')),
      ...Array.from({ length: count }, (_, i) => {
        const now = i + 1 === today.getDate() && at.getMonth() === today.getMonth() && at.getFullYear() === today.getFullYear()
        const day = el('li', { textContent: i + 1, className: now ? 'now' : '' })
        if (now) day.setAttribute('aria-current', 'date')
        return day
      }),
    )
  }
  const go = (by, text, label) => {
    const button = el('button', { type: 'button', textContent: text })
    button.setAttribute('aria-label', label)
    button.addEventListener('click', () => { at = new Date(at.getFullYear(), at.getMonth() + by, 1); draw() })
    return button
  }
  draw()
  return { body: el('div', { className: 'month' }, el('nav', { ariaLabel: 'Month' }, title, go(-1, '←', 'Previous month'), go(1, '→', 'Next month')), days) }
}

function preferences({ settings }) {
  const row = (name, about, { get, set }) => {
    const box = el('input', { type: 'checkbox', checked: get() })
    box.setAttribute('role', 'switch')
    box.addEventListener('change', () => set(box.checked))
    return el('label', {}, el('span', { textContent: name }, el('small', { textContent: about })), box)
  }
  return {
    body: el('div', { className: 'prefs' },
      row('Ink in the water', 'The red behind the top of this page', settings.ink),
      row('Reduce motion', 'Springs in the launcher and these windows', settings.motion)),
  }
}

function preview() {
  const image = el('img', { src: './icon-512.png', width: 512, height: 512, alt: 'The Switchblade app icon', draggable: false })
  let zoom = 1
  const button = (text, by) => {
    const b = el('button', { type: 'button', textContent: text })
    b.addEventListener('click', () => { zoom = by ? Math.min(4, Math.max(.5, zoom * by)) : 1; image.style.transform = `scale(${zoom})` })
    return b
  }
  return { title: 'icon.png', body: el('div', { className: 'peek' }, el('figure', {}, image), el('div', { className: 'bar2' }, button('Smaller', 1 / 1.4), button('Actual size', 0), button('Larger', 1.4))) }
}

function call({ close, about }) {
  const time = el('small'), mute = el('button', { type: 'button', textContent: 'Mute' }), leave = el('button', { type: 'button', textContent: 'Leave', className: 'leave' })
  const you = el('div', {}, el('i', { textContent: 'You' })), other = el('div', {}, el('i', { textContent: 'A' }))
  const line = el('p', { textContent: 'You’re early. So is Ada.' })
  you.firstChild.style.fontSize = '15px'
  mute.setAttribute('aria-pressed', 'false')
  mute.addEventListener('click', () => {
    const on = mute.getAttribute('aria-pressed') !== 'true'
    mute.setAttribute('aria-pressed', on)
    mute.textContent = on ? 'Unmute' : 'Mute'
    line.textContent = on ? 'Ada can’t hear you. Ada could never hear you.' : 'You’re early. So is Ada.'
  })
  leave.addEventListener('click', close)
  let seconds = 0
  const start = () => every(1000, () => {
    time.textContent = `${Math.floor(seconds / 60)}:${pad(seconds % 60)}`
    other.classList.toggle('talk', seconds % 7 > 3)
    seconds++
  })
  return { title: about, body: el('div', { className: 'call' }, el('div', { className: 'faces' }, other, you), line, time, el('div', { className: 'bar2' }, mute, leave)), start, focus: mute }
}

const apps = { Notes: notes, Terminal: terminal, Calculator: calculator, Clock: clock, 'Activity Monitor': monitor, Calendar: calendar, 'System Settings': preferences, Preview: preview, Call: call }

/** The windows floating over the page. Nothing is added to it until something opens. */
export function desk({ from, focus, quiet, touch, settings, stats }) {
  const open = new Map()
  let layer = null, top = 0, count = 0
  const spring = 'linear(0,.112 4.4%,.387 9.6%,.79 16.6%,.963 20.8%,1.049 24.6%,1.077 28.6%,1.069 32.8%,1.011 46%,.996 54%,1)'

  const place = (w, x, y) => {
    const { offsetWidth: width, offsetHeight: height } = w.node, wide = document.documentElement.clientWidth, tall = innerHeight
    w.x = Math.min(Math.max(8, x), Math.max(8, wide - width - 8))
    w.y = Math.min(Math.max(8, y), Math.max(8, tall - Math.min(height, tall - 16) - 8))
    w.node.style.translate = `${w.x}px ${w.y}px`
  }
  const raise = w => {
    if (w.node.classList.contains('front')) return
    for (const other of open.values()) other.node.classList.toggle('front', other === w)
    w.node.style.zIndex = ++top
  }
  const run = w => { if (!w.stop && w.start && !document.hidden) w.stop = w.start() }
  const rest = w => { w.stop?.(); w.stop = null }
  const shown = w => !w.node.hidden && !w.leaving
  // A phone's keyboard would cover the window that just opened, so there the window takes focus itself.
  const enter = w => (touch() ? w.node : w.focus ?? w.node).focus({ preventScroll: true })

  function vanish(w, keep) {
    rest(w)
    const inside = w.node.contains(document.activeElement)
    if (!keep) open.delete(w.name)
    const done = () => { if (keep) { if (w.leaving) w.node.hidden = true } else w.node.remove() }
    w.leaving = true
    w.node.inert = true
    w.node.classList.remove('front')
    const box = from.getBoundingClientRect(), dx = box.left + box.width / 2 - w.x - w.node.offsetWidth / 2, dy = box.top + box.height - w.y - w.node.offsetHeight / 2
    if (quiet() || w.node.hidden) done()
    else w.node.animate(keep
      ? [{ opacity: 1, transform: 'none' }, { opacity: 0, transform: `translate(${dx}px, ${dy}px) scale(.12)` }]
      : [{ opacity: 1, transform: 'none' }, { opacity: 0, transform: 'scale(.96)' }],
    { duration: keep ? 260 : 130, easing: keep ? 'cubic-bezier(.5,0,.8,.5)' : 'ease-in', fill: 'forwards' }).onfinish = done
    if (!inside) return
    const other = [...open.values()].filter(o => o !== w && shown(o)).sort((a, b) => b.node.style.zIndex - a.node.style.zIndex)[0]
    if (other) { raise(other); enter(other) } else focus()
  }

  function appear(w) {
    w.leaving = false
    const minimized = w.node.hidden
    w.node.hidden = false
    w.node.inert = false
    if (minimized) place(w, w.x, w.y)
    for (const old of w.node.getAnimations()) old.cancel()
    if (!quiet()) {
      w.node.animate([{ transform: 'scale(.9)' }, { transform: 'none' }], { duration: 480, easing: spring })
      w.node.animate([{ opacity: 0 }, { opacity: 1 }], { duration: 120 })
    }
    raise(w)
    run(w)
    enter(w)
  }

  function drag(w, handle) {
    handle.addEventListener('pointerdown', e => {
      if (e.button || e.target.closest('button')) return
      const grab = [e.clientX - w.x, e.clientY - w.y]
      handle.setPointerCapture(e.pointerId)
      const move = m => place(w, m.clientX - grab[0], m.clientY - grab[1])
      const drop = () => { handle.removeEventListener('pointermove', move); handle.removeEventListener('pointerup', drop); handle.removeEventListener('pointercancel', drop) }
      handle.addEventListener('pointermove', move)
      handle.addEventListener('pointerup', drop)
      handle.addEventListener('pointercancel', drop)
    })
  }

  function make(name, about) {
    if (!layer) {
      layer = document.body.appendChild(el('div', { className: 'desk' }))
      addEventListener('resize', () => { for (const w of open.values()) if (!w.node.hidden) place(w, w.x, w.y) })
      document.addEventListener('visibilitychange', () => { for (const w of open.values()) if (document.hidden) rest(w); else if (shown(w)) run(w) })
      document.addEventListener('pointerdown', e => { if (!e.target.closest('.win')) for (const w of open.values()) w.node.classList.remove('front') }, true)
    }
    const w = { name, x: 0, y: 0, stop: null, leaving: false }
    const close = () => vanish(w, false)
    Object.assign(w, apps[name]({ close, about, settings, stats }))
    const light = (kind, label, mark, action) => {
      const b = el('button', { type: 'button', className: kind }, svg(`viewBox="0 0 12 12" aria-hidden="true"><path d="${mark}"/>`))
      b.setAttribute('aria-label', label)
      b.addEventListener('click', action)
      return b
    }
    const title = w.title ?? name
    const header = el('header', {}, el('div', { className: 'lights' },
      light('shut', 'Close', 'M4 4L8 8M8 4L4 8', close), light('mini', 'Minimize', 'M3.4 6H8.6', () => vanish(w, true))), el('b', { textContent: title }))
    w.node = el('div', { className: 'win', tabIndex: -1 }, header, el('div', { className: 'body' }, w.body))
    w.node.setAttribute('role', 'dialog')
    w.node.setAttribute('aria-label', title)
    w.node.addEventListener('pointerdown', () => raise(w), true)
    w.node.addEventListener('focusin', () => raise(w))
    w.node.addEventListener('keydown', e => { if (e.key === 'Escape') { e.stopPropagation(); close() } })
    drag(w, header)
    layer.append(w.node)
    open.set(name, w)
    // Each window lands a step down and to the right of the last, starting over the launcher.
    const box = from.getBoundingClientRect(), step = count++ % 6 * 30
    place(w, box.left + Math.max(0, box.width * .42) + step, Math.max(box.top, 0) + 64 + step)
    return w
  }

  return {
    open(name, about) {
      if (!Object.hasOwn(apps, name)) return false
      const w = open.get(name)
      if (w && name === 'Call' && w.title !== about) { rest(w); w.node.remove(); open.delete(name) }
      const now = open.get(name)
      if (now && shown(now)) { raise(now); enter(now) } else appear(now ?? make(name, about))
      return true
    },
    hide(name) { const w = open.get(name); if (w && shown(w)) vanish(w, true) },
    close(name) { const w = open.get(name); if (w) vanish(w, false) },
    restart(name) {
      const w = open.get(name)
      if (w) vanish(w, false)
      setTimeout(() => appear(open.get(name) ?? make(name)), quiet() ? 0 : 320)
    },
  }
}