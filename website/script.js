document.documentElement.classList.add('js');

const navToggle = document.querySelector('[data-nav-toggle]');
const navigation = document.querySelector('[data-nav]');
const copyStatus = document.querySelector('[data-copy-status]');

function closeNavigation() {
  if (!navToggle || !navigation) {
    return;
  }
  navigation.classList.remove('is-open');
  navToggle.setAttribute('aria-expanded', 'false');
}

if (navToggle && navigation) {
  navToggle.addEventListener('click', () => {
    const isOpen = navToggle.getAttribute('aria-expanded') === 'true';
    navToggle.setAttribute('aria-expanded', String(!isOpen));
    navigation.classList.toggle('is-open', !isOpen);
  });

  navigation.querySelectorAll('a').forEach((link) => {
    link.addEventListener('click', closeNavigation);
  });

  document.addEventListener('keydown', (event) => {
    if (event.key === 'Escape' && navToggle.getAttribute('aria-expanded') === 'true') {
      closeNavigation();
      navToggle.focus();
    }
  });

  window.addEventListener('resize', () => {
    if (window.innerWidth > 760) {
      closeNavigation();
    }
  });
}

const screenshotDialog = document.querySelector('[data-screenshot-dialog]');
const screenshotContent = document.querySelector('[data-screenshot-content]');
const screenshotClose = document.querySelector('[data-screenshot-close]');
let activeScreenshotLink = null;

function closeScreenshot() {
  if (screenshotDialog && screenshotDialog.open) {
    screenshotDialog.close();
  }
}

if (screenshotDialog && screenshotContent && screenshotClose) {
  document.querySelectorAll('[data-screenshot]').forEach((link) => {
    link.addEventListener('click', (event) => {
      const thumbnail = link.querySelector('img');
      if (!thumbnail || typeof screenshotDialog.showModal !== 'function') {
        return;
      }

      event.preventDefault();
      activeScreenshotLink = link;
      const image = document.createElement('img');
      image.className = 'screenshot-dialog-image';
      image.src = link.href;
      image.alt = thumbnail.alt;
      screenshotContent.replaceChildren(image);
      screenshotDialog.showModal();
      document.body.classList.add('screenshot-dialog-open');
      screenshotClose.focus();
    });
  });

  screenshotClose.addEventListener('click', closeScreenshot);
  screenshotDialog.addEventListener('click', (event) => {
    if (event.target === screenshotDialog || event.target === screenshotContent) {
      closeScreenshot();
    }
  });
  screenshotDialog.addEventListener('close', () => {
    document.body.classList.remove('screenshot-dialog-open');
    screenshotContent.replaceChildren();
    if (activeScreenshotLink) {
      activeScreenshotLink.focus();
      activeScreenshotLink = null;
    }
  });
}

async function copyText(text) {
  if (navigator.clipboard && window.isSecureContext) {
    return navigator.clipboard.writeText(text);
  }

  const textArea = document.createElement('textarea');
  textArea.value = text;
  textArea.setAttribute('readonly', '');
  textArea.style.position = 'fixed';
  textArea.style.opacity = '0';
  document.body.append(textArea);
  textArea.select();
  const copied = document.execCommand('copy');
  textArea.remove();

  if (!copied) {
    throw new Error('Copy command was rejected');
  }
}

document.querySelectorAll('[data-copy-target]').forEach((button) => {
  const label = button.querySelector('[data-copy-label]');
  const defaultLabel = label ? label.textContent : '';
  let resetTimer;

  button.addEventListener('click', async () => {
    const target = document.getElementById(button.dataset.copyTarget);
    if (!target) {
      return;
    }

    window.clearTimeout(resetTimer);
    try {
      await copyText(target.textContent);
      button.classList.add('is-copied');
      if (label) {
        label.textContent = 'Copied';
      }
      if (copyStatus) {
        copyStatus.textContent = 'Copied to clipboard.';
      }
    } catch {
      if (label) {
        label.textContent = 'Try again';
      }
      if (copyStatus) {
        copyStatus.textContent = 'Copying failed. Select the command and copy it manually.';
      }
    }

    resetTimer = window.setTimeout(() => {
      button.classList.remove('is-copied');
      if (label) {
        label.textContent = defaultLabel;
      }
    }, 2000);
  });
});
