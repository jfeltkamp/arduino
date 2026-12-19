#!/usr/bin/env_python3
import serial
import sys
import traceback
import threading
import time
import json
from obelix_tools import *
from obelix_analog import ObelixAnalog
from obelix_config import ObelixConfig
from obelix_camera import ObelixCamera
from obelix_navigation import ObelixNavigation
from obelix_serial_client import ObelixSerialClient

"""
Structures and controls all communication with arduino and cameras.
"""
class Obelix:

    listener_runs = False
    params = ObelixParams()
    cmd_listener = None
    serial_connected = True
    debug_mode = False

    command_list = []

    # INIT: Start serial communication with Arduino and start serial read ser_listener daemon.
    def __init__(self, socketio):
        self.config = ObelixConfig('config.yml')
        image_path = self.config.get('paths.image_path', "/home/admin/OBELIX")
        self.camera = ObelixCamera(self, image_path)
        self.analog = ObelixAnalog(self)
        self.navigation = ObelixNavigation(self)
        self.camera.start_stream()
        self.socketio = socketio
        self.cmd_go_next = True
        self.serial = ObelixSerialClient(self, self.config.get('serial.port', '/dev/ttyACM0'), self.config.get('serial.baudrate', 115200))
        self.serial.open()

    def __del__(self):
        self.listener_runs = False
        self.cmd_listener.join()
        del self.params
        del self.serial
        print("Obelix: Service closed.")

    # Start ser_listener daemon.
    def run_listener(self):
        self.listener_runs = True
        self.cmd_listener = threading.Thread(target=self.command_list_listener)
        self.cmd_listener.start()
        self.debug_msg("info","Obelix: Listeners running.")

    def update_settings(self, data):
        if isinstance(data, dict):
            self.params.set_params_from_response(data)
            self.socketio.emit('update_settings', self.params.get_position())

    def debug_msg(self, type: str, data):
        if type == "error":
            print(data)
        else:
            print(data, file=sys.stderr)
        if self.debug_mode & isinstance(data, dict):
            self.socketio.emit('debug_msg', { "type": type, "msg": data})

    def unblock_command_list(self):
        self.cmd_go_next = True

    # Command list listener (daemon).
    # Runs in infinite loop. Listens to incoming commands in the command list.
    def command_list_listener(self):
        while self.listener_runs:
            time.sleep(0.1)
            if len(self.command_list) > 0:
                self.command(self.command_list[0])
                self.command_list.pop(0)

    # Extend the command
    # Add single command item or a list of items.
    # Returns false if items have wrong type.
    def command_list_push(self, commands):
        if isinstance(commands, list):
            for command in commands:
                if not isinstance(command, ObelixCommands):
                    return False
            self.command_list.extend(commands)
            return True
        elif isinstance(commands, ObelixCommands):
            self.command_list.append(commands)
            return True
        else:
            return False

    def command(self, command):
        if isinstance(command, ObelixCommands):
            if command.cmd.startswith("ard_"):
                self.arduino_command(command.cmd, command.params, (command.options.find('await') != -1))
            elif command.cmd.startswith("cam_"):
                self.camera_command(command.cmd, command.params, command.options)
            else:
                self.debug_msg("error", f"Obelix: Command {command.cmd} is unknown.")
        else:
            self.debug_msg("error", 'Expected instance of ObelixCommands but got %s ' % type(command))


    # Sends commands to Arduino
    # If option set: awaits response before allows to continue. Times out after 60 seconds.
    def arduino_command(self, cmd, params, await_resp=False):
        if not self.serial.send(cmd, params):
            return
        if await_resp:
            self.cmd_go_next = False
            fired_time = time.time()
            while True:
                time.sleep(0.1)
                if self.cmd_go_next:
                    break
                if time.time() - fired_time > 20:
                    self.debug_msg("warn", f"Command '{cmd}:{params}' timed out.")
                    self.unblock_command_list()

    def arduino_response(self, response: dict):
        type = response.get("type", "none")
        if type == "update":
            if response.get("done", False):
                self.unblock_command_list()
            self.update_settings(response.get("settings", {}))
        # @ToDo handle Error and debug messages - forward to socketIo.
        #   self

    # Method to give access to analog commands (Joystick or webUI).
    def analog_command(self, cmd, instantly=False):
        if instantly:
            # Mode for interrupting commands e.g. danger stop.
            self.command(cmd)
            return True
        elif len(self.command_list) == 0:
            # Mode for analog controller commands (e.g. Joystick). Checks first if command list is in progress.
            self.command(cmd)
            return True
        else:
            return False

    # Empty the command list instantly. E.g. for danger stops or programm breaks.
    def clear_list(self):
        self.command_list.clear()

    def camera_command(self, prc, params, options):
        if prc == "cam_capimg":
            self.camera.capture_image(params, options)
            pass
        elif prc == "cam_preview":
            # self.camera.start_preview()
            pass
        elif prc == "cam_stop_preview":
            # self.camera.stop_preview()
            pass
        elif prc == "cam_set_path":
            # self.camera.set_path(params)
            pass
