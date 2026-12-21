#!/usr/bin/env_python3
from obelix_tools import ObelixCommands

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

    def command(self, command):
        if isinstance(command, dict):
            cmd = command.get('cmd') or ""
            params = command.get('params') or ""
            if cmd:
                self.obelix.analog_command(ObelixCommands(cmd, params, "-"))

    # Enable Arduino steppers.
    def enable(self):
        enable_cmd = ObelixCommands("ard_enable", "1","-")
        if self.obelix.analog_command(enable_cmd):
            self.obelix.debug_msg("info", "Try to enable motor drivers.")
        else:
            self.obelix.debug_msg("info", "Waiting queue is ready. Then re-try to enable motor drivers. ")
            self.obelix.command_list_push(enable_cmd)

    # Disable Arduino steppers.
    def disable(self):
        self.obelix.debug_msg("info", "Try to disable motor drivers")
        self.obelix.command_list_push(ObelixCommands("ard_enable", "0","-"))

    # Danger stop for all steppers.
    def danger_stop(self):
        self.obelix.clear_list()
        self.obelix.cmd_go_next = True
        if self.obelix.analog_command(ObelixCommands("ard_stop", "1","-"), instantly=True):
            return {"message": "Stopped programm an sent danger_stop command."}
        else:
            return {"error": "Failed to send danger_stop command."}

    # Toggle Arduino debug mode.
    def toggle_debug(self):
        self.obelix.debug_mode = not self.obelix.debug_mode
        if self.obelix.debug_mode:
            param = "1"
            self.obelix.debug_msg("info", "Debug mode: ON")
        else:
            param = "0"
            self.obelix.debug_msg("info", "Debug mode: OFF")
        self.obelix.analog_command(ObelixCommands("ard_debug", param,"-"), instantly=True)

    # Function for minor analog adjustments.
    def adjust(self, direction, length):
        return {
            "result": self.obelix.command_list_push(ObelixCommands(f"ard_{direction}", f"{length}", "await"))
        }

    # Fire command GOTO for both axis.
    def goto(self, azi, alt):
        return {
            "result": self.obelix.command_list_push(ObelixCommands("ard_goto", f"{azi}:{alt}", "await"))
        }