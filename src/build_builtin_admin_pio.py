Import("env")

import subprocess
import sys
from pathlib import Path

project_dir = Path(env.subst("$PROJECT_DIR"))
result = subprocess.run([
    sys.executable,
    str(project_dir / "src" / "build_builtin_admin.py"),
    str(project_dir / "admin_password.txt"),
    str(project_dir / "src" / "builtin_admin.h"),
])
if result.returncode != 0:
    env.Exit(1)
