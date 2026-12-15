const $ = selector => document.querySelector(selector);
const all = selector => [...document.querySelectorAll(selector)];
const greetings = [
  '今天想聊点什么？','你好，有什么想聊的？','嗨，我在。','这次想看看什么？',
  '最近在琢磨什么？','有什么我能帮忙的？','今天从哪儿聊起？','有想法了？说来听听。',
  '想到什么了？','想一起看看吗？','今天有什么新想法？','有什么想弄明白的？',
  '想聊聊手头的事吗？','我们从哪儿开始？','想一起理理思路吗？'
];
function enter(element) {
  element.classList.remove('show');
  void element.offsetWidth;
  element.classList.add('show');
}
let greetingTimer;
$('#logo').onclick = () => {
  const el = $('#greeting');
  const choices = greetings.filter(text => text !== el.textContent);
  el.textContent = choices[Math.floor(Math.random()*choices.length)];
  enter(el);
  clearTimeout(greetingTimer);
  greetingTimer = setTimeout(() => el.textContent='', 2800);
};
$('#sign').onclick = () => {
  $('#letter').hidden = !$('#letter').hidden;
  $('#sign').setAttribute('aria-expanded', !$('#letter').hidden);
};
document.addEventListener('keydown',event => {
  if (event.key === 'Escape' && !$('#letter').hidden) $('#sign').click();
});

function updateHeader() {
  $('header').classList.toggle('scrolled', scrollY > 8);
}
window.addEventListener('scroll', updateHeader, {passive:true});
updateHeader();
