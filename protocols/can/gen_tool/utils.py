import os
import cantools

DEFAULT_DBC_DIR = os.path.join(os.path.dirname(os.path.abspath(__file__)), "dbc-files")


def get_dbc_files(keyword: str | None = None, dbc_dir: str = DEFAULT_DBC_DIR) -> cantools.db.Database:
    """Load all .dbc files under `dbc_dir` (filtered by substring `keyword`)."""
    if not os.path.isdir(dbc_dir):
        raise FileNotFoundError(f"DBC directory not found: {dbc_dir}")

    file_paths = []
    for root, _, files in os.walk(dbc_dir, topdown=False):
        for name in sorted(files):
            if name.lower().endswith(".dbc"):
                if keyword is None or keyword in name:
                    file_paths.append(os.path.join(root, name))

    if not file_paths:
        desc = f" matching {keyword!r}" if keyword is not None else ""
        raise FileNotFoundError(f"No .dbc files found{desc} in {dbc_dir}")

    mega_dbc = cantools.database.Database()
    for filename in file_paths:
        with open(filename, "r") as newdbc:
            mega_dbc.add_dbc(newdbc)

    return mega_dbc
