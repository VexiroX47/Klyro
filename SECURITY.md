# Security Policy

## Supported Versions

Security fixes are applied to the latest code on the default branch. Release and backport support will be stated in future release documentation.

## Reporting a Vulnerability

Please do not open a public GitHub issue for a suspected vulnerability.

Report it privately through GitHub's **Security > Advisories > Report a vulnerability** page for this repository. Include:

- A description of the issue and affected component
- Steps or a proof of concept to reproduce it
- Potential impact
- Suggested remediation, if available
- Any relevant logs or configuration, with secrets removed

Do not access or modify data that does not belong to you, and do not perform testing that could disrupt the service or users.

## Response Process

Maintainers aim to acknowledge valid reports within 7 days. The response may include a request for more details, a timeline for remediation, or a decision that the report is not in scope.

When a fix is ready, maintainers will coordinate disclosure and publish a security advisory when appropriate.

## Best Practices

- Never commit credentials, database files, private keys, or tokens.
- Use environment-specific secrets instead of hard-coded values.
- Replace sample or development credentials before deployment.
- Keep dependencies, the C++ toolchain, SQLite, and OpenSSL updated.
- Protect administrative endpoints and authentication tokens.
