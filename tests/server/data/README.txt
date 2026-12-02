test_only_cert.pem / test_only_key.pem: self-signed localhost certificate generated for the
TLS integration test only. Never use in any deployment.
test_only_reload_cert.pem / test_only_reload_key.pem: second self-signed localhost pair (EC P-256,
valid 2026-12-01..2126-11-01) installed by the TLS hot-reload test (I-11).
test_only_expired_cert.pem / test_only_expired_key.pem: EC pair that expired 2021-01-01 (must be rejected).
test_only_other_ec_key.pem: EC P-256 key that does not belong to any certificate (key mismatch case).
Generated with OpenSSL 3.5 `openssl req -x509 -newkey ec -not_before/-not_after`. Never use in any deployment.
