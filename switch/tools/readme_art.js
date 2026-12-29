// The two composed pictures of README.md, from what readme_shots.sh has drawn:
//   node switch/tools/readme_art.js      (needs Microsoft Edge or Chrome; CHROME=path)
// readme_console.jpg is a picture made with Google Flow; its green screen is covered by a
// real picture of the menu. The banner then goes into docs/images/banner.jpg (convert -quality 92).
const fs = require('fs'), os = require('os'), path = require('path');
const { execFileSync } = require('child_process');
const root = path.resolve(__dirname, '../..');
const browser = [process.env.CHROME, 'C:/Program Files (x86)/Microsoft/Edge/Application/msedge.exe',
  'C:/Program Files/Google/Chrome/Application/chrome.exe'].find(f => f && fs.existsSync(f));
const url = file => 'file:///' + path.join(root, file).replace(/\\/g, '/').replace(/ /g, '%20');
const image = name => url('build-switch-test/readme/shots/' + name);

const base = `@font-face{font-family:Rubik;src:url(${url('switch/romfs/fonts/Rubik.ttf')});font-weight:300 900}
*{box-sizing:border-box;margin:0}body{font-family:Rubik;color:#fff;overflow:hidden;background:#07030f}`;

const icon = d => `<svg width="38" height="38" viewBox="0 0 24 24" fill="none" stroke="#fff" stroke-width="1.6" stroke-linecap="round" stroke-linejoin="round">${d}</svg>`;
const features = [
  ['Your games', 'covers, films, play time', '<rect x="3" y="4" width="8" height="8" rx="1.5"/><rect x="13" y="4" width="8" height="8" rx="1.5"/><path d="M3 16h18M3 20h11"/>'],
  ['Living waves', '11 kinds, 9 themes', '<path d="M2 9c4-5 7 5 11 1s5-4 9-1M2 15c4-5 7 5 11 1s5-4 9-1"/>'],
  ['28 consoles', 'opened in your emulators', '<path d="M7 7h10a5 5 0 0 1 5 5v3a3 3 0 0 1-5.4 1.8L15 15H9l-1.600 1.800A3 3 0 0 1 2 15v-3a5 5 0 0 1 5-5zM7 10v3M5.500 11.500h3M16 10.500v.01M18 12.500v.01"/>'],
  ['HOME menu', 'takes its place, if you like', '<path d="M4 11l8-7 8 7M6 10v10h12V10M10 20v-6h4v6"/>'],
];
const banner = `<style>${base}
.back{position:absolute;inset:0 0 -9px;background:linear-gradient(90deg,#070414a6 0,#07041480 480px,#07041400 760px),
  linear-gradient(0deg,#0a0618 0,#0a0618e0 130px,#0a061800 260px),url(${url('switch/tools/readme_console.jpg')}) -250px -398px/1900px}
.logo{position:absolute;left:84px;top:96px;width:300px}
h1{position:absolute;left:84px;top:250px;font-size:60px;line-height:70px;font-weight:600;letter-spacing:-1.5px}
p{position:absolute;left:86px;top:420px;font-size:25px;line-height:36px;color:#ddd2f0;font-weight:400}
.screen{position:absolute;left:764px;top:139.500px;width:611px;height:353.500px;object-fit:cover}
.row{position:absolute;left:84px;right:84px;top:600px;display:flex;border-top:1px solid #ffffff30;padding-top:28px}
.row div{flex:1;display:flex;gap:16px;align-items:center}.row b{display:block;font-size:22px;font-weight:600}.row span{font-size:17px;color:#cfc3e6}
</style><div class="back"></div><img class="logo" src="${url('switch/romfs/logo_switchxmb.png')}">
<h1>The PS3 menu,<br>on your Switch</h1><p>A free homebrew launcher<br>with waves of its own</p>
<img class="screen" src="${image('theme_neon.png')}">
<div class="row">${features.map(([a, b, d]) => `<div>${icon(d)}<section><b>${a}</b><span>${b}</span></section></div>`).join('')}</div>`;

const themes = ['neon', 'ocean', 'sakura', 'emerald', 'sunset', 'aurora'];
const page = `<style>${base}body{background:transparent}.g{display:grid;grid-template-columns:repeat(3,1fr);gap:14px;width:1600px}
.g div{position:relative;height:295px;border-radius:12px;overflow:hidden}.g img{width:100%;display:block}
.g b{position:absolute;left:20px;bottom:16px;font-size:23px;font-weight:500}</style><div class="g">` +
  themes.map(name => `<div><img src="${image(`theme_${name}.png`)}"><b>${name[0].toUpperCase() + name.slice(1)}</b></div>`).join('') + '</div>';

function draw(name, html, width, height) {
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'readme-'));
  fs.writeFileSync(path.join(dir, 'page.html'), '<!doctype html><meta charset="utf-8">' + html);
  execFileSync(browser, ['--headless', '--disable-gpu', '--hide-scrollbars', '--allow-file-access-from-files', '--force-device-scale-factor=1.25',
    `--user-data-dir=${path.join(dir, 'profile')}`, `--window-size=${width},${height}`, `--screenshot=${path.join(root, 'docs/images', name)}`,
    '--virtual-time-budget=3000', '--default-background-color=00000000', 'file:///' + path.join(dir, 'page.html').replace(/\\/g, '/')], { stdio: 'ignore', timeout: 40000 });
}
draw('banner.png', banner, 1600, 720);
draw('themes.png', page, 1600, 604);
