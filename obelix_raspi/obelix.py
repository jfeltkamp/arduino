#!/usr/bin/env_python3
import serial
import sys
import traceback
import threading
import time
import json
from obelix_tools import *
from obelix_command import ObelixCommand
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

    command_queue = []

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
        self.await_fired_time = 0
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
        self.cmd_listener = threading.Thread(target=self.command_queue_listener)
        self.cmd_listener.start()
        self.debug_msg("info","Obelix: Listeners running.")

    # Command list listener (daemon).
    # Runs in infinite loop. Listens to incoming commands in the command list.
    def command_queue_listener(self):
        counter = 0
        while self.listener_runs:
            time.sleep(0.1)
            counter += 1
            if (len(self.command_queue) > 0) and self.cmd_go_next:
                self.exec_command(self.command_queue[0])
                self.command_queue.pop(0)
            if not self.cmd_go_next:
                if time.time() - self.await_fired_time > 20:
                    self.unblock_command_queue()
                    self.debug_msg("warn", f"Command timed out.")
                    counter = 0
                if counter % 30 == 0:
                    self.analog_command(ObelixCommand("ard_status", "", {"timing": ObelixCommand.EXEC_FORCE_NOW}))
                    self.debug_msg("warn", f"Requested status.")
                    counter = 0


    # Delegate single or multiple commands:
    # to execute immediately or put them to the queue.
    #   Driven by Obelix-Command options.
    def delegate_command(self, command):
        if isinstance(command, list):
            # Handle list of commands recursive e.g. snail shots.
            for cmd in command:
                if isinstance(cmd, ObelixCommand):
                    self.delegate_command(cmd)
        elif isinstance(command, ObelixCommand):
            # Delegate single command to execute immediately or put to queue.
            queue_opt = command.options.get("queue")
            if queue_opt == ObelixCommand.QUEUE_APPEND:
                self.command_queue.append(command)
            elif queue_opt == ObelixCommand.QUEUE_PREPEND:
                self.command_queue.insert(0, command)
            else:
                self.analog_command(command)

    def unblock_command_queue(self):
        self.cmd_go_next = True

    # Method to give access to analog commands (Joystick or webUI).
    def analog_command(self, command):
        if not isinstance(command, ObelixCommand):
            return False
        timing_opt = command.options.get("timing")
        if timing_opt == ObelixCommand.EXEC_FORCE_NOW:
            # Mode for interrupting commands in critical state e.g. danger stop.
            self.exec_command(command)
            return True
        elif timing_opt == ObelixCommand.EXEC_ASAP:
            # Mode for interrupting commands with uncritical state (e.g. pause queue).
            self.command_queue.insert(0, command)
            return True
        elif (timing_opt == ObelixCommand.EXEC_NOW_OR_NEVER) and (len(self.command_queue) == 0) and self.cmd_go_next:
            # Mode for analog controller commands (e.g. Joystick). Checks first if command list is in progress.
            self.exec_command(command)
            return True
        else:
            return False

    def exec_command(self, command):
        if isinstance(command, ObelixCommand):
            if command.options.get("await") == ObelixCommand.AWAIT_RESPONSE:
                self.cmd_go_next = False
                self.await_fired_time = time.time()
                self.debug_msg("info", 'Set queue to await response: %s ' % command.cmd)
            if command.cmd.startswith("ard_"):
                # Sends commands to Arduino by serial connection.
                self.serial.send(command.cmd, command.params, command.options)
            elif command.cmd.startswith("cam_"):
                self.camera_command(command.cmd, command.params, command.options)
            else:
                self.debug_msg("error", f"Obelix: Command {command.cmd} is unknown.")
        else:
            self.debug_msg("error", f"Expected instance of ObelixCommand but got: {type(command)}")

    def arduino_response(self, response: dict):
        type = response.get("type", "none")
        if type == "update":
            if response.get("done", False):
                self.unblock_command_queue()
            self.update_settings(response.get("settings", {}))
        # @ToDo handle Error and debug messages - forward to socketIo.
        self.debug_msg("info", f"Response from Arduino: {json.dumps(response)}")

    # Empty the command list instantly. E.g. for danger stops or programm breaks.
    def clear_list(self):
        self.command_queue.clear()

    def camera_command(self, prc, params, options):
        if prc == "cam_capimg":
            self.camera.capture_image(options.get("filename", "image"), options.get("cam", "cam_a"))
            pass
        if prc == "cam_snailshot":
            self.camera.snail_shot(cols=options.get("snail_cols"), rows=options.get("snail_rows"), cam=options.get("cam", "cam_a"))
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

    # Update frontend with current settings.
    def update_settings(self, data):
        if isinstance(data, dict):
            self.params.set_params_from_response(data)
            self.socketio.emit('update_settings', self.params.get_position())

    # Display log messages local and in the frontend console.
    def debug_msg(self, type: str, data):
        if type == "error":
            print(data, file=sys.stderr)
        elif self.debug_mode:
            print(data)
            self.socketio.emit('debug_msg', { "type": type, "msg": data})
