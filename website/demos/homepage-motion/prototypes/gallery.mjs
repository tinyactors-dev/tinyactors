/** Review-only playback controls. The original homepage components stay passive. */
export function controls(wrapper, scene, title, player, { controlsAbove = false } = {}) {
  if (scene === 'ant') {
    wrapper.querySelector('video').controls = true;
    return;
  }

  const group = document.createElement('div');
  group.className = 'review-playback';
  group.setAttribute('role', 'group');
  group.setAttribute('aria-label', `${title} playback`);
  const button = document.createElement('button');
  button.type = 'button';
  const position = document.createElement('input');
  position.type = 'range';
  position.min = '0';
  position.max = String(player.seconds);
  position.step = 'any';
  position.setAttribute('aria-label', `Seek ${title}`);
  const time = document.createElement('output');
  time.setAttribute('aria-hidden', 'true');
  group.append(button, position, time);
  if (controlsAbove) wrapper.prepend(group);
  else wrapper.append(group);

  const motion = matchMedia('(prefers-reduced-motion: reduce)');
  let elapsed = motion.matches ? player.seconds : 0;
  let frame = null;
  let previous = null;
  let attempted = false;
  function paint() {
    player.render(elapsed);
    position.value = String(elapsed);
    time.textContent = `${Math.floor(elapsed)} / ${Math.ceil(player.seconds)} s`;
    button.textContent = frame !== null ? 'Pause' : elapsed >= player.seconds ? 'Replay' : 'Play';
  }
  function stop() {
    if (frame !== null) cancelAnimationFrame(frame);
    frame = null;
    previous = null;
  }
  function tick(now) {
    if (previous !== null) elapsed = Math.min(player.seconds, elapsed + (now - previous) / 1000);
    previous = now;
    if (elapsed < player.seconds) frame = requestAnimationFrame(tick);
    else stop();
    paint();
  }
  function play() {
    attempted = true;
    if (elapsed >= player.seconds) elapsed = 0;
    frame = requestAnimationFrame(tick);
    paint();
  }
  button.addEventListener('click', () => {
    if (frame !== null) { stop(); paint(); }
    else play();
  });
  function seek(at, resume = false) {
    attempted = true;
    stop();
    elapsed = Math.max(0, Math.min(player.seconds, at));
    if (resume) play();
    else paint();
  }
  position.addEventListener('input', () => seek(position.valueAsNumber));
  wrapper.addEventListener('motion-seek', ({ detail }) => seek(detail.time, detail.play));

  const visibility = new IntersectionObserver(([entry]) => {
    if (entry.isIntersecting && !attempted && !motion.matches) play();
    else if (!entry.isIntersecting && frame !== null) { stop(); paint(); }
  }, { threshold: .35 });
  visibility.observe(wrapper);
  motion.addEventListener('change', () => {
    if (motion.matches) { stop(); elapsed = player.seconds; paint(); }
  });
  paint();
}
