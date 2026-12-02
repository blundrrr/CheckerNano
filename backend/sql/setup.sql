-- Run once as a PostgreSQL superuser:
--   sudo -u postgres psql -f sql/setup.sql
-- Replace the password before running, and use the same value in .env.
CREATE USER checkerdeviceuser WITH PASSWORD 'CHANGE_ME_STRONG_PASSWORD';
CREATE DATABASE checkerdevice OWNER checkerdeviceuser;
