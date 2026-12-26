
class ObelixSerialConverter:

    def __init__(self, obelix):
        self.obelix = obelix

    def convert_command(self, ard_cmd, params) -> dict:
        self.obelix.debug_msg("info", f"New Command => {ard_cmd} -> {params}")
        values = [int(v) for v in params.split(":") if v != ""]

        match ard_cmd.lower():
            case "ard_home":
                return {
                    "to": "align",
                    "cmd": "setpos",
                    "x": values[0],
                    "y": values[1],
                }
            case "ard_home_f":
                return {
                    "to": "focus",
                    "cmd": "setpos",
                    "x": values[0],
                }
            case "ard_left":
                # Erwartet: number of steps
                return {
                    "to": "align",
                    "cmd": "adjust",
                    "axis": "x",
                    "steps": -values[0],
                }
            case "ard_right":
                # Erwartet: number of steps
                return {
                    "to": "align",
                    "cmd": "adjust",
                    "axis": "x",
                    "steps": values[0],
                }
            case "ard_up":
                # Erwartet: number of steps
                return {
                    "to": "align",
                    "cmd": "adjust",
                    "axis": "y",
                    "steps": values[0],
                }
            case "ard_down":
                # Erwartet: number of steps
                return {
                    "to": "align",
                    "cmd": "adjust",
                    "axis": "y",
                    "steps": -values[0],
                }
            case "ard_goto":
                # Erwartet: x-position:y_position
                return {
                    "to": "align",
                    "cmd": "goto",
                    "x": values[0],
                    "y": values[1],
                }
            case "ard_goto_f":
                # Erwartet: x-position:y_position
                return {
                    "to": "focus",
                    "cmd": "goto",
                    "x": values[0],
                }
            case "ard_runspeed":
                # Erwartet: x-speed:y-speed
                return {
                    "to": "align",
                    "cmd": "runspeed",
                    "src": "raspi",
                    "x": values[0],
                    "y": values[1],
                }
            case "ard_f":
                # Erwartet: x-position
                return {
                    "to": "focus",
                    "cmd": "runspeed",
                    "src": "raspi",
                    "x": values[0],
                }
            case "ard_enable":
                # Erwartet: x-position
                return {
                    "to": "all",
                    "cmd": "enable",
                    "src": "raspi",
                    "enable": values[0],
                }
            case "ard_debug":
                return {
                    "to": "all",
                    "cmd": "debug",
                    "src": "raspi",
                    "enable": values[0],
                }
            case "ard_status":
                return {
                    "cmd": "status"
                }

            case _:
                return {
                    "cmd": "unknown",
                    "raw_cmd": ard_cmd,
                    "raw_params": values,
                }

    def response(self, response) -> dict:
        if isinstance(response, dict):
            if response.get("type") == "status":
                return {
                    "type": "update",
                    "settings": {
                        "x": int(response.get("align",{}).get("x", {}).get("pos", 0)),
                        "vx": int(response.get("align",{}).get("x", {}).get("speed", 0)),
                        "y": int(response.get("align",{}).get("y", {}).get("pos", 0)),
                        "vy": int(response.get("align",{}).get("x", {}).get("speed", 0)),
                        "f": int(response.get("focus",{}).get("x", {}).get("pos", 0)),
                        "vf": int(response.get("focus",{}).get("x", {}).get("speed", 0)),
                    },
                    "done": (int(response.get("focus", {}).get("moving", 0)) == 0) &
                            (int(response.get("focus", {}).get("mode", 0)) == 0) &
                            (int(response.get("align", {}).get("moving", 0)) == 0) &
                            (int(response.get("align", {}).get("mode", 0)) == 0),
                }
            elif response.get("type") == "error":
                return response
        else:
            self.obelix.debug_msg("error", f"Unexpected serial response: {response}")
        return {}