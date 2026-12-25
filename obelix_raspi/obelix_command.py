
class ObelixCommand:

    # Queue behaviour of command.
    # OPTION: queue
    ANALOG          = 0     # (Default) Bypass queue and try to execute immediately.
    QUEUE_APPEND    = 1     # Wait until all commands currently in the queue are executed. (e.g. for command series)
    QUEUE_PREPEND   = 2     # Push to the front of the queue, and wait for queue continues. (e.g. for stop & go series)

    # Timing for begin of execution.
    # OPTION: timing
    EXEC_NOW_OR_NEVER   = 0     # Execute only if queue is empty and not waiting for response. (e.g. Joystick commands)
    EXEC_ASAP           = 1     # (Default) Push to queue if system busy.
    EXEC_FORCE_NOW      = 2     # Execute even if queue is running or waiting for response. (e.g. for danger_stop)

    # Timing for end of execution.
    # OPTION: await
    CONTINUE       = 0  # (Default) Don't wait, continue.
    AWAIT_RESPONSE = 1  # Execute and wait for response before next command can be fired.

    def __init__(self, cmd, params, options={}):
        self.cmd = cmd
        self.params = params
        self.options = options
        self.set_options(options)

    def __del__(self):
        print ('__del__', self.cmd, self.params)

    def set_options(self, opts):
        if isinstance(opts, dict):
            queue = opts.get('queue')
            if queue and isinstance(queue, int) and self.ANALOG < queue <= self.QUEUE_PREPEND:
                self.options['queue'] = queue
            else:
                self.options['queue'] = self.ANALOG

            timing = opts.get('timing')
            if timing and isinstance(timing, int) and self.EXEC_NOW_OR_NEVER < timing <= self.EXEC_FORCE_NOW:
                self.options['timing'] = timing
            else:
                self.options['timing'] = self.EXEC_NOW_OR_NEVER

            wait = opts.get('await')
            if wait and isinstance(wait, int) and self.CONTINUE < wait <= self.AWAIT_RESPONSE:
                self.options['await'] = wait
            else:
                self.options['await'] = self.CONTINUE
        else:
            raise ValueError("Invalid options.")

