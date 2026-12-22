# Accessibility

We aim to keep Klyro usable by people with diverse abilities. Klyro includes a C++ REST API, command-line server, and an OpenGL desktop client. Documentation, API behavior, and graphical controls can all create accessibility barriers.

## Standards

When accessibility-related features or interfaces are added, we aim to follow applicable WCAG 2.2 guidance and, where relevant, WAI-ARIA Authoring Practices.

## API and Documentation

The project will:

- Use descriptive names and clear error messages
- Keep API behavior consistent and predictable
- Provide meaningful HTTP status codes and machine-readable validation errors
- Avoid relying on color or other sensory characteristics in user-facing output
- Maintain readable, structured documentation
- Provide configurable movement, jump, and sprint key bindings in the desktop client
- Persist camera sensitivity, field-of-view, and shift-lock preferences between launches
- Keep editor undo/redo and copy/paste available through keyboard shortcuts
- Avoid communicating gameplay state through color alone
- Preserve text alternatives for informative images

## Desktop Client

The client Settings page provides camera and movement controls, including
rebindable movement, jump, and sprint keys. The settings are stored locally in
the user's application configuration directory. Studio supports Ctrl+Z/Ctrl+Y
for undo/redo and Ctrl+C/Ctrl+V for copying and pasting the selected object.
These controls improve customization but do not yet provide full keyboard
navigation or screen-reader support for the graphical interface.

## Reporting an Accessibility Issue

Please open an issue using the accessibility issue template. Include the affected endpoint or documentation page, assistive technology or browser used, and steps to reproduce when possible. Do not include credentials or personal data.
