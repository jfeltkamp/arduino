#!/usr/bin/env_python3
import json

class ObelixCommands:
    def __init__(self, cmd, params, options):
        self.cmd = cmd
        self.params = params
        self.options = options

    # Queue behaviour of command.
    QUEUE_BYPASS    = 0     # (Default) Bypass queue and try to execute immediately.
    QUEUE_APPEND    = 1     # Wait until all commands currently in the queue are executed. (e.g. for command series)
    QUEUE_PREPEND   = 2     # Push to the front of the queue, and wait for queue continues. (e.g. for stop & go series)
    QUEUE_CLEAR     = 3     # Clear the queue and push to the empty queue. (e.g. for danger_stop or manual interruptions)

    # Timing for begin of execution.
    EXEC_ASAP           = 0     # (Default) Push to queue if system is busy.
    EXEC_NOW_OR_NEVER   = 1     # Execute only if queue is empty and not waiting for response. (e.g. Joystick commands)
    EXEC_FORCE_NOW      = 2     # Execute even if queue is running or waiting for response. (e.g. for danger_stop)

    # Timing for end of execution.
    CONTINUE       = 0  # (Default) Don't wait, continue.
    AWAIT_RESPONSE = 1  # Execute and wait for response before next command can be fired.

"""
    Decode Payload from Arduino into response object.
    
    Should contain at least these params:
    status <string>: e.g. success / error / ...
    message <string>: Text describing the error or successful command.
    data <object>: Contains the status params forwarded to the central ObelixParams.
"""
class ObelixPayload:
    status = ""
    data = {}
    def __init__(self, payload):
        self.__dict__ = json.loads(payload)

class ObelixParams:

    def __init__(self):
        # Positions
        self.x = 0
        self.y = 0
        self.f = 0
        self.deg_x = 0.0
        self.deg_y = 0.0
        self.vx = 0.0
        self.vy = 0.0
        # Steppers acceleration.
        self.acc = 1000
        # axis steps per revolution
        self.spr = 80000

        # axis
        self.mpa = 20000 # max position axis (+-)
        self.va = 800
        self.va1 = 10
        self.va2 = 512
        # direction definitions
        self.dx = 1 # increase steps turns right => positive
        self.dy = 1 # increase steps turns up => negative
        self.df = -1 # increase steps focuses further => positive
        # Speed of focus
        self.mpf = 5000 # max position focus (+-)
        self.vf = 800
        self.vf1 = 10
        self.vf2 = 512
        self.calc_deg()

    def set_params_from_response(self, response):
        for key in response:
            if key in self.__dict__:
                self.__dict__[key] = response[key]
        self.calc_deg()

    def calc_deg(self):
        self.get_deg_from_coords(self.__dict__)

    # Complete given dict with derived degrees. (This can be used externally)
    def get_deg_from_coords(self, pos):
        if pos['x'] is not None and pos['y'] is not None:
            pos['deg_x'] = round(360 * (pos['x'] % self.spr) / self.spr, 2)
            if pos['deg_x'] < 0:
                pos['deg_x'] = 360 + pos['deg_x']
            pos['deg_y'] = round(360 * pos['y'] / self.spr, 2)

    def get_lcd(self, param):
        if param == "x":
            return f"{self.deg_x}:0_0"
        elif param == "y":
            return f"{self.deg_y}:0_1"

    def get_position(self):
        return {
            "x": self.x,
            "y": self.y,
            "f": self.f,
            "vx": self.vx,
            "vy": self.vy,
            "vf": self.vf,
            "deg_x": self.deg_x,
            "deg_y": self.deg_y,
        }
