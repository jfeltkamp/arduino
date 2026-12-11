
class ObelixSerialConverter:

    def __init__(self, obelix):
        self.obelix = obelix

    def command(self, ard_cmd, params) -> dict:
        print(f"Params ---> {ard_cmd} -> {params}")
        values = [int(v) for v in params.split(":") if v != ""]

        match ard_cmd.lower():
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
            case "ard_runspeed":
                # Erwartet: x-speed:y-speed
                return {
                    "to": "align",
                    "cmd": "runspeed",
                    "x": values[0] - 512,
                    "y": values[1] - 512,
                }
            case "ard_f":
                # Erwartet: x-position
                return {
                    "to": "focus",
                    "cmd": "runspeed",
                    "x": values[0] - 512,
                }

            case _:
                return {
                    "cmd": "unknown",
                    "raw_cmd": ard_cmd,
                    "raw_params": values,
                }

    def response(self, cmd, params) -> dict:

        return {}