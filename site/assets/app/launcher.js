// Fetches the live launcher once its stills are up and near the screen. They stay if it can't run.
const shots = document.querySelector('#app .shots')
let started = false

function start(pressed) {
  if (started) return
  started = true
  import('./live.js').then(({ boot }) => boot({ pressed, lost: fallBack })).catch(fallBack)
}

// Storage has its own drawing for browsers without WebGPU.
function fallBack(reason) {
  console.info(`The launcher is showing stills. ${reason?.message ?? reason}`)
  const script = document.createElement('script')
  script.src = new URL('../../storage.js', import.meta.url)
  document.body.append(script)
}

if (!navigator.gpu || typeof WebAssembly !== 'object') fallBack('This browser has no WebGPU.')
else {
  // Asking for less motion, or less data, keeps the stills until the launcher is pressed.
  shots.addEventListener('pointerdown', () => start(true), { once: true })
  if (!matchMedia('(prefers-reduced-motion: reduce)').matches && !navigator.connection?.saveData) {
    const idle = window.requestIdleCallback ?? (run => setTimeout(run, 200)), begin = () => idle(() => start(false))
    const near = new IntersectionObserver(([entry]) => {
      if (!entry.isIntersecting) return
      near.disconnect()
      if (document.readyState === 'complete') begin()
      else addEventListener('load', begin, { once: true })
    }, { rootMargin: '300px' })
    near.observe(shots)
  }
}