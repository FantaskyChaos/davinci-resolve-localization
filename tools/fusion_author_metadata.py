"""Shared author metadata for native Fusion Setting generators."""

from __future__ import annotations

import json
from typing import Any


AUTHOR_COMMENTS = "©Copyright by 脏鱼_FantaSkyChaos\nbilibili@脏鱼_FantaSkyChaos"
AUTHOR_CONTROL_ID = "FantaSkyChaos"
AUTHOR_CONTROL_LABEL = "Bilibili@脏鱼_FantaSkyChaos"
AUTHOR_URL = "https://space.bilibili.com/2139948?spm_id_from=333.788.0.0"


class GenerationError(RuntimeError):
    pass


def quote(value: Any) -> str:
    if value is None:
        value = ""
    return json.dumps(str(value), ensure_ascii=False)


def setting_comments(*, semver: str | None = None, iteration: str | None = None) -> str:
    parts = [value for value in (iteration, f"SemVer {semver}" if semver else None) if value]
    return AUTHOR_COMMENTS if not parts else f"{AUTHOR_COMMENTS}\n模板版本：{' / '.join(parts)}"


def emit_author_comments_input(
    indent: str = "\t\t\t\t", *, semver: str | None = None, iteration: str | None = None
) -> str:
    return f'{indent}Comments = Input {{ Value = {quote(setting_comments(semver=semver, iteration=iteration))}, }},'


def emit_author_user_control(indent: str = "\t\t\t\t") -> str:
    script = "\n".join(
        [f'os.execute(\'open "" "{AUTHOR_URL}"\')', f'os.execute(\'start "" "{AUTHOR_URL}"\')']
    )
    return f'''{indent}{AUTHOR_CONTROL_ID} = {{
{indent}\tINP_Integer = false,
{indent}\tLBLC_DropDownButton = false,
{indent}\tINPID_InputControl = "ButtonControl",
{indent}\tBTNCS_Execute = {quote(script)},
{indent}\tIC_ControlPage = -1,
{indent}\tINP_External = false,
{indent}\tLINKID_DataType = "Number",
{indent}\tINP_Passive = true,
{indent}\tLINKS_Name = {quote(AUTHOR_CONTROL_LABEL)},
{indent}}},'''


def apply_author_metadata(
    text: str, *, semver: str | None = None, iteration: str | None = None
) -> str:
    """Add author metadata to one generated outer GroupOperator."""
    comments_line = emit_author_comments_input(semver=semver, iteration=iteration)
    if comments_line not in text:
        inputs_marker = "\n\t\t\tInputs = ordered() {"
        if text.count(inputs_marker) != 1:
            raise GenerationError("author metadata requires one outer GroupOperator Inputs table")
        text = text.replace(inputs_marker, inputs_marker + "\n" + comments_line, 1)

    if f"\n\t\t\t\t{AUTHOR_CONTROL_ID} = {{" not in text:
        control = emit_author_user_control()
        controls_marker = "\n\t\t\tUserControls = ordered() {"
        if text.count(controls_marker) == 1:
            text = text.replace(controls_marker, controls_marker + "\n" + control, 1)
        elif text.count(controls_marker) == 0:
            group_end = "\n\t\t}\n\t},\n\tActiveTool"
            if text.count(group_end) != 1:
                raise GenerationError("author metadata could not locate outer GroupOperator end")
            new_end = "\n\t\t\tUserControls = ordered() {\n" + control + "\n\t\t\t}" + group_end
            text = text.replace(group_end, "," + new_end, 1)
        else:
            raise GenerationError("author metadata found multiple outer UserControls tables")

    if text.count("{") != text.count("}"):
        raise GenerationError("author metadata produced unbalanced braces")
    return text
