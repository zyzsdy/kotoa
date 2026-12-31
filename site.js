const $ = (selector) => document.querySelector(selector)
const all = (selector) => [...document.querySelectorAll(selector)]
const copy = {
  zh: {
    monitor: '耳机里只有来宾和音乐。音乐在压缩前就送到耳机，你说话时，自己听到的伴奏音量保持不变。',
    call: '来宾只听到你的麦克风。把通话软件的麦克风设为 CABLE Output，就能避免把来宾自己的声音送回去。',
    traceText: '从一个输出反向查看所有接入的声音，检查连麦时有没有把来宾的声音送回去。',
    liveText: '锁定路由，专心调节常用推子。选择要监视的输出，查看真峰值和最近 60 秒的响度曲线。',
  },
  en: {
    ending: '.',
    title: 'Kotoa · Open-source audio routing and mixing for Windows',
    features: 'Features',
    download: 'Download',
    faq: 'FAQ',
    docs: 'Docs',
    release: 'Kotoa v0.4.0 is out',
    headline: 'Control every ',
    accent: 'sound',
    intro: 'An open-source audio router and mixer for Windows streamers.',
    sub: 'Mix separately for OBS, headphones and calls on one canvas.',
    windows: 'Download for Windows',
    guide: 'Quick start',
    canvas: 'Routing',
    trace: 'Trace',
    live: 'Live mixer',
    canvasText: 'Drag a cable to route audio. Select it to adjust just that send.',
    traceText: 'Trace an output back to its sources and check for audio that could echo back to your guest.',
    liveText:
      'Lock the routing and focus on your faders. Monitor true peak and the last 60 seconds of loudness.',
    who: 'Who hears what?',
    try: 'Select an output to explore the Guest stream scene.',
    broadcast:
      'Viewers hear you and your guest. When you speak, a sidechain compressor turns down the music.',
    monitor:
      'Hear your guest and the music. Your headphones get the track before compression, so its level stays steady as you talk.',
    call: 'Your guest hears only your mic. Choose CABLE Output as the call input to keep their voice out of the return mix.',
    mic: 'Microphone',
    music: 'Music',
    guest: 'Guest',
    obs: 'OBS stream',
    phones: 'Headphones',
    chat: 'Voice call',
    fx: 'Clearer vocals',
    fxText:
      'Gate background noise between phrases and shape your voice with EQ. Each mixer has its own chain of VST3 or VST2 effects.',
    hardware: 'Independent monitoring',
    hardwareText:
      'Use shared or exclusive WASAPI, or connect an ASIO interface. Turn down your headphones without changing the stream.',
    controls: 'Hands-on control',
    controlsText:
      'Watch loudness and ride the faders in an always-on-top strip. Mute a mic or switch scenes with a hotkey or Stream Deck.',
    get: 'Get Kotoa',
    install: 'Download installer',
    zip: 'ZIP archive',
    notes: 'Release notes, source and SHA-256 checksums',
    req: 'What do I need to run Kotoa?',
    reqText:
      'We recommend Windows 11 x64. Capturing individual apps requires Windows build 20348 or later. Both packages need the',
    driver: 'Do I need a virtual cable for OBS?',
    driverText:
      'No. Install the included x64 OBS plugin from Kotoa, add a Kotoa audio source in OBS and select the matching channel. You can use up to four channels.',
    obsDocs: 'OBS guide',
    start: 'What should I check before going live?',
    startText:
      'Lower your headphone level. Check the mic, headphones and outputs before confirming capture and playback. Trace the call output to check for echo, then make a short test recording in OBS.',
    update: 'Will my scenes survive an upgrade?',
    updateText:
      'Yes. Quit Kotoa and run the new installer. It reuses the installation folder. Your scenes and settings live in your user directory.',
    versions: 'Releases',
    issues: 'Report an issue',
  },
  ja: {
    ending: ' です。',
    title: 'Kotoa · Windows 向けオープンソースの音声ルーティング・ミキサー',
    features: '機能',
    download: 'ダウンロード',
    faq: 'よくある質問',
    docs: '使い方',
    release: 'Kotoa v0.4.0 公開',
    headline: '音の流れを',
    accent: '自在に',
    intro: 'Windows 向けのオープンソース配信ミキサー。',
    sub: 'OBS、ヘッドホン、通話の音を個別に調整。',
    windows: 'Windows 版を入手',
    guide: 'はじめに',
    canvas: 'ルーティング',
    trace: '経路確認',
    live: '配信卓',
    canvasText: 'ケーブルをドラッグして音源をつなぎ、線を選んで送り先ごとに音量を調整できます。',
    traceText: '出力から音源までたどって、通話相手の声が相手に戻っていないか確認できます。',
    liveText: '配線をロックしてフェーダー操作に集中。トゥルーピークと直近 60 秒のラウドネスを確認できます。',
    who: '誰に何が聞こえる？',
    try: '出力を選んで「通話配信」シーンの音の流れを確認してみましょう。',
    broadcast:
      '視聴者にはあなたとゲストの会話が聞こえます。あなたが話すと、サイドチェインコンプレッサーが BGM を下げます。',
    monitor: 'ヘッドホンにはゲストの声と圧縮前の BGM が届きます。あなたが話しても BGM の音量は変わりません。',
    call: '通話アプリのマイクに CABLE Output を選択。相手に届くのはあなたの声だけで、相手の声は戻りません。',
    mic: 'マイク',
    music: 'BGM',
    guest: 'ゲスト',
    obs: 'OBS 配信',
    phones: 'モニター',
    chat: '通話',
    fx: '聞き取りやすい声に',
    fxText:
      'ノイズゲートで無音時の雑音を抑え、EQ で音色を調整。ミキサーごとに VST3 や VST2 のエフェクトを使えます。',
    hardware: 'モニターを個別に調整',
    hardwareText:
      'WASAPI の共有・排他モードや ASIO 対応機器を利用できます。配信の音量を保ったままヘッドホンの音を下げられます。',
    controls: '配信中も手元で操作',
    controlsText:
      '最前面に表示したバーでラウドネスを確認し、音量を調整。ショートカットや Stream Deck でミュートやシーン切替もできます。',
    get: 'Kotoa をダウンロード',
    install: 'インストーラー',
    zip: 'ZIP 版',
    notes: 'リリースノート、ソース、SHA-256',
    req: '動作環境は？',
    reqText:
      'Windows 11 x64 を推奨します。アプリごとの音声取得には Windows ビルド 20348 以降が必要です。両パッケージに必要なランタイムは',
    driver: 'OBS に仮想オーディオデバイスは必要？',
    driverText:
      '不要です。Kotoa から付属の x64 OBS プラグインをインストールし、OBS で Kotoa の音声ソースを追加して対応するチャンネルを選びます。最大 4 系統まで使えます。',
    obsDocs: 'OBS 設定ガイド',
    start: '初配信前に確認することは？',
    startText:
      'モニター音量を下げ、マイク、ヘッドホン、各出力を確認してから入出力を許可します。通話相手の声が戻っていないことを確認し、OBS で短くテスト録音しましょう。',
    update: '更新時にシーンはどうなる？',
    updateText:
      'そのまま残ります。Kotoa を終了し、新しいインストーラーを実行してください。インストール先は引き継がれ、シーンと設定はユーザーフォルダーに保存されます。',
    versions: 'リリース',
    issues: '不具合報告',
  },
}
copy.zh.title = document.title
for (const el of all('[data-t]')) copy.zh[el.dataset.t] = el.textContent

let lang,
  view = 'canvas',
  output = 'broadcast'
function showView(key) {
  view = key
  const url = 'img/' + key + '-' + lang + '.png'
  $('.shot').href = $('.shot img').src = url
  $('.shot img').alt = 'Kotoa · ' + copy[lang][key]
  $('#caption').textContent = copy[lang][key + 'Text']
  for (const b of all('[data-view]')) b.setAttribute('aria-pressed', b.dataset.view === key)
}

function route(key) {
  output = key
  const svg = $('.diagram svg')
  const mix = { broadcast: [0, 1, 2], monitor: [1, 2], call: [0] }[key]
  const target = all('[data-out]').findIndex((b) => b.dataset.out === key)
  all('[data-out]').forEach((b, i) => b.setAttribute('aria-pressed', i === target))
  svg.replaceChildren()
  all('.sources span').forEach((el, i) => {
    const color = ['#42caff', '#ae91ff', '#3ed3ae'][i]
    el.style.setProperty('--dot', color)
    el.classList.toggle('off', !mix.includes(i))
    if (!mix.includes(i)) return
    const path = document.createElementNS('http://www.w3.org/2000/svg', 'path')
    const y = i * 100 + 50,
      end = target * 100 + 50
    path.setAttribute('d', 'M0 ' + y + ' C52 ' + y + ' 48 ' + end + ' 100 ' + end)
    path.setAttribute('stroke', color)
    path.setAttribute('vector-effect', 'non-scaling-stroke')
    svg.append(path)
  })
  $('.result').textContent = copy[lang][key]
}

function translate(locale) {
  lang = locale
  document.documentElement.lang = lang === 'zh' ? 'zh-CN' : lang
  document.title = copy[lang].title
  $('select').value = lang
  $('#language').textContent = $('select').selectedOptions[0].textContent
  for (const el of all('[data-t]')) el.textContent = copy[lang][el.dataset.t]
  showView(view)
  route(output)
}
const requested = new URL(location.href).searchParams.get('lang') || navigator.language.split('-')[0]
translate(['zh', 'en', 'ja'].includes(requested) ? requested : 'en')
$('select').onchange = (e) => {
  translate(e.target.value)
  const url = new URL(location.href)
  url.searchParams.set('lang', lang)
  history.replaceState(null, '', url)
}
for (const b of all('[data-view]')) b.onclick = () => showView(b.dataset.view)
for (const b of all('[data-out]')) b.onclick = () => route(b.dataset.out)
function toggleMenu(open) {
  $('nav').classList.toggle('open', open)
  $('#menu').setAttribute('aria-expanded', open)
}
document.addEventListener('click', (e) =>
  toggleMenu(!!e.target.closest('#menu') && !$('nav').classList.contains('open')),
)
document.addEventListener('keydown', (e) => {
  if (e.key === 'Escape' && $('nav').classList.contains('open')) {
    toggleMenu(false)
    $('#menu').focus()
  }
})

// Draw a ribbon of phase-shifted curves at the device's pixel density.
function drawWave() {
  const canvas = $('#wave')
  const ctx = canvas.getContext('2d')
  const w = canvas.clientWidth,
    h = canvas.clientHeight,
    ratio = Math.min(2, devicePixelRatio)
  const small = w < 700
  canvas.width = w * ratio
  canvas.height = h * ratio
  ctx.scale(ratio, ratio)
  const base = h - 208 - (small ? 58 : 144)
  const amp = small ? 42 : 135
  function glow(x, y, r, color) {
    const g = ctx.createRadialGradient(x, y, 0, x, y, r)
    g.addColorStop(0, color)
    g.addColorStop(1, 'transparent')
    ctx.fillStyle = g
    ctx.fillRect(x - r, y - r, r * 2, r * 2)
  }
  glow(w * 0.08, base - 20, w * 0.32, '#006eaf48')
  glow(w * 0.94, base - 20, w * 0.32, '#5936bc50')
  const ink = ctx.createLinearGradient(0, 0, w, 0)
  for (const [offset, color] of [
    [0, '#03a2ff'],
    [0.12, '#36e5ff'],
    [0.28, '#278fff'],
    [0.46, '#366de5'],
    [0.64, '#526afa'],
    [0.83, '#8e6bff'],
    [0.93, '#ca96ff'],
    [1, '#7050ff'],
  ])
    ink.addColorStop(offset, color)
  ctx.globalCompositeOperation = 'lighter'
  ctx.strokeStyle = ctx.fillStyle = ink
  const tau = 2 * Math.PI
  function wave(x, t) {
    const angle = x * tau * 2.3
    return (
      base +
      amp *
        (0.8 * Math.cos(angle + 1.1 + t * 1.6) +
          0.45 * Math.sin(x * tau * 3.4 - 2.2 - t * 1.1) +
          0.34 * Math.cos(x * tau * 4.6 + t * 3.3) +
          0.55 * t +
          0.17 * Math.sin(t * 6 + x * 10))
    )
  }
  for (let i = 0; i <= 76; i++) {
    const t = i / 76
    ctx.globalAlpha = (0.11 + 0.45 * (1 - t) ** 4 + 0.16 * t ** 5) * (small ? 0.55 : 1)
    ctx.lineWidth = i === 0 ? 1.6 : 0.8
    ctx.beginPath()
    for (let x = 0; x < w + 3; x += 3) ctx.lineTo(x, wave(x / w, t))
    ctx.stroke()
  }
  let seed = 64
  const random = () => (seed = (seed * 16807) % 2147483647) / 2147483647
  for (let i = 0; i < w * 1.3; i++) {
    const x = random() * w,
      y = wave(x / w, random()) + (random() - 0.5) * amp * 3.2
    const size = random() ** 4 * 1.7 + 0.45
    ctx.globalAlpha = random() ** 2 * 0.78
    ctx.fillRect(x, y, size, size)
  }
  ctx.globalCompositeOperation = 'destination-in'
  ctx.globalAlpha = 1
  const fade = ctx.createLinearGradient(0, 0, w, 0)
  for (const [stop, alpha] of [
    [0, 1],
    [0.15, 1],
    [0.27, 0.36],
    [0.36, 0.035],
    [0.64, 0.035],
    [0.73, 0.36],
    [0.85, 1],
    [1, 1],
  ])
    fade.addColorStop(stop, 'rgba(0,0,0,' + (small ? 0.73 : alpha) + ')')
  ctx.fillStyle = fade
  ctx.fillRect(0, 0, w, h)
}
new ResizeObserver(drawWave).observe($('#wave'))
