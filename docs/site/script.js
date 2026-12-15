const shots = {
  wake: ['wake-light', 'wake-dark', '唤醒后显示的紧凑输入框'],
  composer: ['composer', 'composer-dark', '附上屏幕截图，输入「为什么报错？」'],
  chat: ['chat', 'chat-dark', 'FlashAsk 指出第 5 行末尾少了分号'],
  history: ['history-light', 'history', '本地对话历史']
};
function picture(img, name, dark) {
  const [day, night, alt] = shots[name];
  const src = 'previews/' + (dark ? night : day) + '.png';
  if (img.getAttribute('src') === src) return;
  img.src = src;
  img.alt = alt;
  enter(img);
}
let dark = true;
let attached = true;
function hero() {
  picture($('#floating'), attached ? 'composer' : 'wake', dark);
  $('#floating').classList.toggle('wake', !attached);
  $('#shortcut').setAttribute('aria-pressed', attached);
  all('[data-mode]').forEach(btn => btn.setAttribute('aria-pressed', (btn.dataset.mode === 'dark') === dark));
}
$('#shortcut').onclick = () => { attached = !attached; hero(); };
all('[data-mode]').forEach(btn => btn.onclick = () => {
  dark = btn.dataset.mode === 'dark';
  hero();
  updateDemo();
});
const cases = [
  ['这里为什么','报错？','编译器指向了 return 那一行。<br>我盯了半天，漏掉的分号却在上一行。','chat','试试补上第 5 行的分号。'],
  ['这句话，','怎么理解？','读到一个陌生的说法，连着上下文一起问。<br>弄明白以后，接着读下一句。','wake','可以只粘贴想问的那一段。'],
  ['从哪里','开始讲？','给明天的分享列了几个关键词。<br>我翻出当初的报错，决定从那个分号讲起。','history','按 Ctrl + H，翻回之前的对话。']
];
let current = 0;
const scenes = $('#scenarios');
const stage = $('.scene-stage');
const cards = all('.page');
const hours = all('.hours button');
const picker = $('.picker');
const toggle = $('#scene-toggle');
const list = $('#scene-list');
const options = all('#scene-list button');

function setMenu(open) {
  toggle.setAttribute('aria-expanded', open);
  list.hidden = !open;
  if (open) options[current].focus({preventScroll:true});
}
toggle.onclick = () => setMenu(list.hidden);
picker.addEventListener('keydown', event => {
  const key = event.key;
  if (key === 'Enter' && !list.hidden) {
    event.preventDefault();
    const index = options.indexOf(event.target);
    if (index >= 0) chooseScene(index);
    return;
  }
  if (key === 'Escape' && !list.hidden) {
    setMenu(false);
    toggle.focus({preventScroll:true});
    return;
  }
  if (!['ArrowDown','ArrowUp','Home','End'].includes(key)) return;
  event.preventDefault();
  if (list.hidden) setMenu(true);
  const index = options.indexOf(document.activeElement);
  const next = key === 'Home' ? 0 : key === 'End' ? options.length - 1 :
    (index + (key === 'ArrowDown' ? 1 : -1) + options.length) % options.length;
  options[next].focus({preventScroll:true});
});
document.addEventListener('pointerdown', event => {
  if (!list.hidden && !picker.contains(event.target)) setMenu(false);
});
picker.addEventListener('focusout', event => {
  if (!picker.contains(event.relatedTarget)) setMenu(false);
});

function showScene(index) {
  if (current === index) return;
  if (!list.hidden) {
    setMenu(false);
    toggle.focus({preventScroll:true});
  }
  const previous = current;
  current = index;
  scenes.dataset.case = current;
  cards.forEach((card,i) => {
    card.classList.toggle('leaving', i === previous);
    card.dataset.depth = (i - current + cards.length) % cards.length;
    card.inert = i !== current;
    hours[i].setAttribute('aria-pressed', i === current);
    options[i].setAttribute('aria-selected', i === current);
  });
  const [first, last, description, , note] = cases[current];
  $('#scene-toggle span').textContent = options[current].textContent;
  $('#question').innerHTML = first + '<br><em>' + last + '</em>';
  $('#description').innerHTML = description;
  $('#number').textContent = '0' + (current + 1);
  $('#note').textContent = note;
  if (!current) updateSemicolon();
}

// A click and a scroll select the same position within the sticky track.
function sceneTrack() {
  const start = scenes.getBoundingClientRect().top + scenes.clientTop;
  return {offset: $('header').offsetHeight - start, travel: scenes.clientHeight - stage.offsetHeight};
}
function chooseScene(index) {
  const next = (index + cases.length) % cases.length;
  if (!list.hidden) {
    setMenu(false);
    toggle.focus({preventScroll:true});
  }
  if (next === current) return;
  const {offset,travel} = sceneTrack();
  window.scrollBy({top:travel * (next + .5) / cards.length - offset, behavior:'instant'});
  showScene(next);
}
options.forEach((option,i) => option.onclick = () => chooseScene(i));
hours.forEach((btn,i) => btn.onclick = () => chooseScene(i));
$('#prev').onclick = () => chooseScene(current - 1);
$('#next').onclick = () => chooseScene(current + 1);

function updateSemicolon() {
  const fixed = $('#semi').getAttribute('aria-pressed') === 'true';
  $('#semi').setAttribute('aria-label', fixed ? '移除分号' : '补上分号');
  $('#note').textContent = fixed ? '编译通过。屏幕上终于出现了 42。' : cases[0][4];
  $('#description').innerHTML = fixed ? '补上分号，编译通过。<br>光标还在刚才那一行。' : cases[0][2];
}
$('#semi').onclick = () => {
  $('#semi').setAttribute('aria-pressed', $('#semi').getAttribute('aria-pressed') !== 'true');
  updateSemicolon();
};
const modal = $('dialog');
$('#full').onclick = () => {
  picture($('dialog img'), cases[current][3], current === 2);
  modal.showModal();
};
modal.onclick = event => { if (!event.target.matches('img')) modal.close(); };
const steps = all('article');
function updateDemo() {
  const {offset,travel} = sceneTrack();
  if (travel > 0) showScene(Math.max(0, Math.min(cards.length - 1, Math.floor(offset / travel * cards.length))));
  const focal = innerHeight * .53;
  const index = steps.reduce((active, step, i) => step.getBoundingClientRect().top <= focal ? i : active, 0);
  steps.forEach((step,i) => step.classList.toggle('active', i === index));
  picture($('#demo'), Object.keys(shots)[index], dark);
}
let pending = false;
window.addEventListener('scroll', () => {
  if (pending) return;
  pending = true;
  requestAnimationFrame(() => { updateDemo(); pending = false; });
}, {passive:true});
window.addEventListener('resize',updateDemo);
updateDemo();
