<script>
    import { onMount, onDestroy } from 'svelte';
    import { isInteger } from "$lib/helper.js";
    import socketIo from '$lib/socket.js';
    import IntervalRunner from "$lib/interval-runner.js";
    import JoystickController from '$lib/joystick.js';
    import FocusController from '$lib/focus.js';

    const intervalLength = 400
    const maxIdleTime = 10000

    let { toggle } = $props()

    let joystick = null;
    let focus = null;
    let runnerJoystick = null;
    let runnerFocus = null;

    onMount(() => {
      runnerJoystick = new IntervalRunner({
        conditionCallback: (data) => {
          const xValid = isInteger(data?.x) && data.x !== 0;
          const yValid = isInteger(data?.y) && data.y !== 0;
          return xValid || yValid
        },
        intervalCallback: (data) => {
          // Place cmd code here.
          const cmdData = {
            cmd: "ard_runspeed",
            params: `${data?.x ?? 0}:${data?.y ?? 0}`,
            options: data?.options ?? {},
          }
          console.log('Emit command JOYSTICK:', cmdData)
          socketIo.command(cmdData)
        },
        intervalTime: intervalLength,
        maxIdleTime: maxIdleTime,
        runOnceOnStop: true,
      });
      joystick = new JoystickController(document.getElementById('joys-stick'), (coords) => {
        runnerJoystick.update(coords)
      });

      //
      runnerFocus = new IntervalRunner({
        conditionCallback: (data) => {
          return isInteger(data?.f) && data.f !== 0;
        },
        intervalCallback: (data) => {
          // Place cmd code here.
          const cmdData = {
            cmd: "ard_f",
            params: `${data?.f ?? 0}`,
            options: data?.options ?? {},
          }
          console.log('Emit command FOCUS:', cmdData)
          socketIo.command(cmdData)
        },
        intervalTime: intervalLength,
        maxIdleTime: maxIdleTime,
        runOnceOnStop: true,
      });
      focus = new FocusController(document.getElementById("joys-slide"), (coords) => {
        runnerFocus.update(coords)
      });
    });

    onDestroy(() => {
      if (joystick) {
        joystick.destroy()
      }
      if (focus) {
        focus.destroy()
      }
      if (runnerJoystick) {
        runnerJoystick.destroy()
      }
    })
</script>

<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 781 710">
    <defs>
        <circle id="joys-def-cir2" r="80" cy="0"/>
        <path id="joys-def-arrow" d="M0 -120 -40 -100 40 -100z"/>
        <rect id="joys-def-slide" width="100" height="100" transform="translate(335 -50)" rx="15" ry="15" />
    </defs>
    <g id="joys" transform="translate(320 355)">
        <use id="joys-arrow-top" href="#joys-def-arrow"/>
        <use id="joys-arrow-right" href="#joys-def-arrow" transform="rotate(90)"/>
        <use id="joys-arrow-left" href="#joys-def-arrow" transform="rotate(-90)"/>
        <use id="joys-arrow-bottom" href="#joys-def-arrow" transform="rotate(180)"/>
        <!-- Adjust here                                  v -->
        <use id="joys-stick" href="#joys-def-cir2" style="transform: translate(0px, 0px)"/>


        <use id="joys-arrow-top" href="#joys-def-arrow" transform="translate(385 30)"/>
        <use id="joys-arrow-top" href="#joys-def-arrow" transform="translate(385 -30) rotate(180)"/>
        <!-- Adjust here                                    v -->
        <use id="joys-slide" href="#joys-def-slide"  style="transform: translateY(0px)"/>
        <a href="#toggle" onclick={toggle} role="button" tabindex="0" aria-label="Change to adjustment tool">
            <g id="joys-swap" transform="translate(-250,250)">
                <circle class="element" r="36" />
                <g transform="translate(-30,-30) scale(2.5)">
                    <path id="joys-swap" d="M6.121 13c-.553 0-1 .448-1 1s.447 1 1 1h1.465l-3.293 3.293c-.391.391-.391 1.023 0 1.414.195.195.451.293.707.293s.512-.098.707-.293l3.414-3.414v1.707c0 .552.447 1 1 1s.879-.448.879-1v-5h-4.879zM7 11c.552 0 1-.448 1-1v-2h2c.553 0 1-.448 1-1s-.447-1-1-1h-3.999l-.001 4c0 .552.447 1 1 1zM17 13c-.553 0-1 .448-1 1v2h-2c-.553 0-1 .448-1 1s.447 1 1 1h4v-4c0-.552-.447-1-1-1zM18.293 4.293l-3.293 3.293v-1.586c0-.552-.447-1-1-1s-1 .448-1 1v5h5c.552 0 1-.448 1-1s-.447-1-1-1h-1.586l3.293-3.292c.391-.391.391-1.023 0-1.414s-1.023-.392-1.414-.001z"/>
                </g>
            </g>
        </a>
    </g>
</svg>

<style>
    svg {
        width: 100%;
        height: 100%;
        object-fit: contain;
        object-position: center center;
    }
    .element,
    #joys use {
        fill: var(--background);
        stroke: var(--border-color);
        stroke-width: 4;
        stroke-linejoin: round;
    }
    #joys #joys-swap {
        fill: var(--color);
        cursor: pointer;
    }
    #joys #joys-slide,
    #joys #joys-stick {
        fill: #888;
        cursor: pointer;
    }
</style>