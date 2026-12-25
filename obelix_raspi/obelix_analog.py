#!/usr/bin/env_python3
from obelix_command import ObelixCommand

"""
    Calculate value from analog input (0-1023) between min and max.
    
    @return (-max_v <= n <= -min_v) OR (min_v <= n <= max_v). 
"""
def get_val_from_analog(analog, invert=False):
    analog_int = int(analog)
    val = analog_int - 512
    if invert:
        return -val
    return val

class ObelixAnalog:

    def __init__(self, obelix):
        self.obelix = obelix
        self.speed_x = 0
        self.speed_y = 0
        self.speed_f = 0

    # Register command from external source (Svelte App)
    def register_command(self, command):
        if isinstance(command, dict):
            cmd = command.get('cmd') or ""
            params = command.get('params') or ""
            options = command.get('options') or {}
            if cmd:
                self.obelix.delegate_command(ObelixCommand(cmd, params, options))
                return
        self.obelix.debug_msg("error", "Failed to register command. %s" % json.dumps(command))

    # Danger stop for all steppers.
    def danger_stop(self):
        self.obelix.clear_list()
        self.obelix.cmd_go_next = True
        if self.obelix.delegate_command(ObelixCommand("ard_stop", "1",{"timing": ObelixCommand.EXEC_FORCE_NOW})):
            self.obelix.debug_msg("warn", "Stopped programm an sent danger_stop command.")
        else:
            self.obelix.debug_msg("error", "Failed to send danger_stop command.")
        return {}


    # Toggle Arduino debug mode.
    def toggle_debug(self):
        toggle = not self.obelix.debug_mode
        if self.obelix.debug_mode:
            param = "0"
            self.obelix.debug_msg("info", "Debug mode: OFF")
        else:
            param = "1"
        self.obelix.debug_mode = toggle
        self.obelix.delegate_command(ObelixCommand("ard_debug", param,{"timing": ObelixCommand.EXEC_FORCE_NOW}))

        # self.obelix.debug_mode = not self.obelix.debug_mode
        if self.obelix.debug_mode:
            self.obelix.debug_msg("info", "Debug mode: ON")
        return {}