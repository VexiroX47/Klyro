# Accessibility

We aim to keep Klyro usable by people with diverse abilities. This repository currently provides a C++ REST API and command-line server rather than a graphical interface, but documentation and API behavior can still create accessibility barriers.

## Standards

When accessibility-related features or interfaces are added, we aim to follow applicable WCAG 2.2 guidance and, where relevant, WAI-ARIA Authoring Practices.

## API and Documentation

The project will:

- Use descriptive names and clear error messages
- Keep API behavior consistent and predictable
- Provide meaningful HTTP status codes and machine-readable validation errors
- Avoid relying on color or other sensory characteristics in user-facing output
- Maintain readable, structured documentation
- Support keyboard use for any future graphical interface
- Preserve text alternatives for informative images

## Reporting an Accessibility Issue

Please open an issue using the accessibility issue template. Include the affected endpoint or documentation page, assistive technology or browser used, and steps to reproduce when possible. Do not include credentials or personal data.
