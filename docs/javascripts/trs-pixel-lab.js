/*
 * TRS Pixel Lab behaviour for the hosted user docs.
 *
 * Animated GIFs: each image gets a Pause/Play control. Pausing freezes the
 * frame on screen (drawn to a canvas, same-origin); playing restores the GIF.
 * Users with prefers-reduced-motion start paused. Mermaid is rendered by
 * Material itself and themed in the stylesheet (--md-mermaid-* variables).
 */
(function () {
  "use strict";

  var reduceMotion = window.matchMedia && window.matchMedia("(prefers-reduced-motion: reduce)").matches;

  function pauseGif(img) {
    if (img.dataset.trsStill) {
      return;
    }
    var canvas = document.createElement("canvas");
    canvas.width = img.naturalWidth;
    canvas.height = img.naturalHeight;
    canvas.getContext("2d").drawImage(img, 0, 0);
    img.dataset.trsAnimated = img.getAttribute("src");
    img.dataset.trsStill = canvas.toDataURL("image/png");
    img.src = img.dataset.trsStill;
  }

  function playGif(img) {
    if (!img.dataset.trsAnimated) {
      return;
    }
    img.src = img.dataset.trsAnimated;
    delete img.dataset.trsStill;
  }

  function attachGifControl(img) {
    if (img.dataset.trsControl) {
      return;
    }
    img.dataset.trsControl = "1";
    var button = document.createElement("button");
    button.type = "button";
    button.className = "trs-gif-toggle";
    var paused = false;

    function label() {
      button.textContent = paused ? "Play animation" : "Pause animation";
    }

    function setPaused(next) {
      if (next === paused) {
        return;
      }
      paused = next;
      if (paused) {
        if (img.complete && img.naturalWidth) {
          pauseGif(img);
        } else {
          paused = false;
        }
      } else {
        playGif(img);
      }
      label();
    }

    button.addEventListener("click", function () {
      setPaused(!paused);
    });

    img.insertAdjacentElement("afterend", button);
    label();

    if (reduceMotion) {
      if (img.complete) {
        setPaused(true);
      } else {
        img.addEventListener("load", function () {
          setPaused(true);
        }, { once: true });
      }
    }
  }

  function attachGifControls() {
    var gifs = document.querySelectorAll(".md-typeset img[src$='.gif']");
    for (var i = 0; i < gifs.length; i++) {
      attachGifControl(gifs[i]);
    }
  }

  function init() {
    attachGifControls();
  }

  if (document.readyState === "loading") {
    document.addEventListener("DOMContentLoaded", init);
  } else {
    init();
  }
})();
