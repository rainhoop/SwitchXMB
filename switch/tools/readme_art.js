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

const banner = `<style>${base}
.back{position:absolute;inset:0 0 -9px;background:linear-gradient(90deg,#070414a6 0,#07041480 480px,#07041400 760px),
  linear-gradient(0deg,#0a0618c0 0,#0a061800 110px),url(${url('switch/tools/readme_console.jpg')}) -250px -398px/1900px}
.logo{position:absolute;left:84px;top:96px;width:300px}
h1{position:absolute;left:84px;top:250px;font-size:60px;line-height:70px;font-weight:600;letter-spacing:-1.5px}
p{position:absolute;left:86px;top:420px;font-size:25px;line-height:36px;color:#ddd2f0;font-weight:400}
.screen{position:absolute;left:764px;top:139.500px;width:611px;height:353.500px;object-fit:cover}
</style><div class="back"></div><img class="logo" src="${url('switch/romfs/logo_switchxmb.png')}">
<h1>The PS3 menu,<br>on your Switch</h1><p>A free homebrew launcher<br>with waves of its own</p>
<img class="screen" src="${image('theme_neon.png')}">`;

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
draw('banner.png', banner, 1600, 620);
draw('themes.png', page, 1600, 604);
