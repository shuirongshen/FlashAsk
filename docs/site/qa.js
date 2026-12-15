const topics = all('.questions section');
const links = all('.contents a');

let activeLink;
function markSection() {
  // Let the final heading reach the reading line even on tall displays.
  const remaining = document.documentElement.scrollHeight - innerHeight - scrollY;
  const line = Math.max(innerHeight * .38, innerHeight - remaining - $('footer').offsetHeight);
  const index = topics.reduce((last, topic, i) => topic.getBoundingClientRect().top <= line ? i : last, 0);
  if (links[index] === activeLink) return;
  activeLink?.removeAttribute('aria-current');
  activeLink = links[index];
  activeLink.setAttribute('aria-current', 'location');
}

function openAnswer() {
  const target = document.getElementById(location.hash.slice(1));
  if (target instanceof HTMLDetailsElement) {
    target.open = true;
    target.scrollIntoView({block:'start', behavior:'instant'});
  }
  markSection();
}
window.addEventListener('hashchange', openAnswer);
window.addEventListener('scroll', markSection, {passive:true});
window.addEventListener('resize', markSection);
document.addEventListener('toggle', markSection, true);
openAnswer();
