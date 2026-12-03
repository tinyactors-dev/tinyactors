// The deployment figure is an illustration of four distinct host actions.
// It plays once in view. The original drawing and caption are the fallback.
const stageNames = ['load', 'spawn', 'message', 'migrate'];
const stageDuration = 1100;
const duration = stageNames.length * stageDuration;

class DeploymentPlayback {
  constructor(figure, motion) {
    this.figure = figure;
    this.motion = motion;
    this.controls = figure.querySelector('.preview-deploy__controls');
    this.button = this.controls.querySelector('button');
    this.pulse = figure.querySelector('[data-deploy-pulse]');
    this.routes = stageNames.map(name => {
      const path = figure.querySelector(`[data-route="${name}"]`);
      return { path, length: path.getTotalLength() };
    });
    this.elapsed = 0;
    this.step = -1;
    this.frame = null;
    this.started = null;

    this.controls.hidden = false;
    this.button.addEventListener('click', () => this.toggle());
    this.motion.addEventListener('change', () => this.reset());
    this.reset();
  }

  reset() {
    this.stop();
    this.elapsed = 0;
    this.step = -1;
    delete this.figure.dataset.stage;
    delete this.figure.dataset.ended;
    this.pulse.setAttribute('visibility', 'hidden');
    this.label(this.motion.matches ? 'Show next deployment step' : 'Play deployment animation');
  }

  label(text) {
    this.button.setAttribute('aria-label', text);
    this.button.title = text;
  }

  toggle() {
    if (this.motion.matches) {
      this.step = (this.step + 1) % stageNames.length;
      this.figure.dataset.stage = stageNames[this.step];
    } else if (this.frame !== null) {
      this.stop();
    } else {
      this.play();
    }
  }

  play() {
    if (this.motion.matches || this.frame !== null) return;
    if (this.elapsed >= duration) this.reset();
    this.figure.dataset.playing = '';
    this.label('Pause deployment animation');
    this.frame = requestAnimationFrame(now => this.tick(now));
  }

  stop() {
    if (this.frame === null) return;
    cancelAnimationFrame(this.frame);
    this.frame = null;
    this.started = null;
    delete this.figure.dataset.playing;
    if (!this.motion.matches) this.label(this.elapsed > 0 ? 'Resume deployment animation' : 'Play deployment animation');
  }

  tick(now) {
    this.started ??= now - this.elapsed;
    this.elapsed = now - this.started;
    if (this.elapsed >= duration) {
      this.stop();
      delete this.figure.dataset.stage;
      this.figure.dataset.ended = '';
      this.pulse.setAttribute('visibility', 'hidden');
      this.label('Replay deployment animation');
      return;
    }

    const index = Math.floor(this.elapsed / stageDuration);
    if (this.step !== index) {
      this.step = index;
      this.figure.dataset.stage = stageNames[index];
    }
    const progress = Math.min(1, (this.elapsed % stageDuration) / (stageDuration * .72));
    const { path, length } = this.routes[index];
    const point = path.getPointAtLength(length * progress);
    this.pulse.setAttribute('cx', point.x);
    this.pulse.setAttribute('cy', point.y);
    this.pulse.setAttribute('visibility', progress < 1 ? 'visible' : 'hidden');
    this.frame = requestAnimationFrame(time => this.tick(time));
  }
}

const motion = matchMedia('(prefers-reduced-motion: reduce)');
const figure = document.querySelector('.preview-deploy');
if (figure && document.body.dataset.design !== 'field-guide') {
  const playback = new DeploymentPlayback(figure, motion);
  if ('IntersectionObserver' in window) {
    let offered = false;
    const visibility = new IntersectionObserver(([entry]) => {
      if (!entry.isIntersecting) {
        playback.stop();
      } else if (entry.intersectionRatio >= .45 && !offered) {
        offered = true;
        if (playback.elapsed === 0) playback.play();
      }
    }, { threshold: [0, .45] });
    visibility.observe(figure);
  }
}

if ('IntersectionObserver' in window) {
  const illustrations = new IntersectionObserver(entries => {
    for (const { target, isIntersecting } of entries) {
      if (!isIntersecting) continue;
      target.dataset.illuminated = '';
      illustrations.unobserve(target);
    }
  }, { threshold: .35 });
  for (const art of document.querySelectorAll('.preview-hero-art, .preview-exhibit')) illustrations.observe(art);
}
