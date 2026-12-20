/**
 * Executes a callback at a fixed interval using the most recently received data.
 *
 * - While the condition is TRUE, the interval runs (started on first matching data).
 * - Incoming data only replaces the stored payload; the timer is never restarted.
 * - If the condition turns FALSE, the interval stops. Optionally, the callback
 *   is executed one final time (see `runOnceOnStop`).
 * - If no update arrives within `maxIdleTime`, the interval stops automatically
 *   (safety net against endless execution).
 */
export default class IntervalRunner {
  /**
   * @param {Object}   options
   * @param {(data: any) => boolean} options.conditionCallback - Returns true if the data
   *        satisfies the condition for running the interval.
   * @param {(data: any) => void}    options.intervalCallback  - Function executed on every tick.
   * @param {number}   options.intervalTime  - Interval length in milliseconds.
   * @param {number}   options.maxIdleTime   - Max. time in ms the interval may run without
   *        receiving a data update before it is stopped automatically.
   * @param {boolean}  [options.runOnceOnStop=false] - Execute the callback one last time
   *        when the condition becomes FALSE.
   * @param {boolean}  [options.runImmediately=true] - Execute the callback immediately when
   *        the interval starts instead of waiting for the first tick.
   */
  constructor({
                conditionCallback,
                intervalCallback,
                intervalTime,
                maxIdleTime,
                runOnceOnStop = false,
                runImmediately = true,
              }) {
    if (typeof conditionCallback !== 'function' || typeof intervalCallback !== 'function') {
      throw new TypeError('conditionCallback and intervalCallback must be functions.');
    }
    if (!(intervalTime > 0) || !(maxIdleTime > 0)) {
      throw new RangeError('intervalTime and maxIdleTime must be positive numbers.');
    }

    this.conditionCallback = conditionCallback;
    this.intervalCallback = intervalCallback;
    this.intervalTime = intervalTime;
    this.maxIdleTime = maxIdleTime;
    this.runOnceOnStop = runOnceOnStop;
    this.runImmediately = runImmediately;

    this.latestData = undefined;   // most recently received payload
    this.lastUpdateTimestamp = 0;  // time of the last update() call
    this.timerId = null;           // handle of the running interval
  }

  /** True while the interval is active. */
  get isRunning() {
    return this.timerId !== null;
  }

  /**
   * Feed a new data object into the runner. Call this every time new data arrives.
   * @param {any} data
   */
  update(data) {
    this.latestData = data;
    this.lastUpdateTimestamp = Date.now();

    if (this.conditionCallback(data)) {
      this.#start();
    } else {
      this.#stop(this.runOnceOnStop);
    }
  }

  /** Manually stop the interval (no final execution) and clear stored data. */
  destroy() {
    this.#stop(false);
    this.latestData = undefined;
  }

  // --- internal helpers ---------------------------------------------------

  #start() {
    // Already running: the new data is picked up on the next tick, no restart needed.
    if (this.isRunning) return;

    if (this.runImmediately) {
      this.#execute();
    }
    this.timerId = setInterval(() => this.#tick(), this.intervalTime);
  }

  #stop(runFinalExecution) {
    if (!this.isRunning) return;

    clearInterval(this.timerId);
    this.timerId = null;

    if (runFinalExecution) {
      this.#execute();
    }
  }

  #tick() {
    // Safety net: stop if no update has arrived within maxIdleTime
    if (Date.now() - this.lastUpdateTimestamp >= this.maxIdleTime) {
      this.#stop(false);
      return;
    }
    this.#execute();
  }

  #execute() {
    try {
      this.intervalCallback(this.latestData);
    } catch (error) {
      // An error in the callback must not kill the interval
      console.error('IntervalRunner: error in intervalCallback', error);
    }
  }
}
