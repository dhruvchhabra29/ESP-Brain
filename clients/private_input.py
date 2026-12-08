"""Read local secrets only when the terminal can hide input."""

import getpass
import warnings


def read_secret(prompt):
    with warnings.catch_warnings():
        warnings.simplefilter("error", getpass.GetPassWarning)
        try:
            return getpass.getpass(prompt)
        except (EOFError, getpass.GetPassWarning):
            raise ValueError("A private interactive terminal is required") from None
