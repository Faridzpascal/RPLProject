<?php
/**
 * Helper Validasi & Skema Akun Pengguna (Register & Reset Password)
 * Smart Plant Dashboard - University RPL IoT Project
 */

/**
 * Memastikan kolom `email` dan `recovery_code_hash` tersedia pada tabel `users`
 * untuk kompatibilitas database yang dibuat sebelum fitur ini ditambahkan.
 */
function ensureUserRecoverySchema(PDO $db): void {
    static $checked = false;
    if ($checked) {
        return;
    }

    $columnsStmt = $db->query("SHOW COLUMNS FROM `users`");
    $columns = array_column($columnsStmt->fetchAll(), 'Field');

    if (!in_array('email', $columns, true)) {
        $db->exec("ALTER TABLE `users` ADD COLUMN `email` VARCHAR(120) NULL UNIQUE AFTER `username`");
    }

    if (!in_array('recovery_code_hash', $columns, true)) {
        $db->exec("ALTER TABLE `users` ADD COLUMN `recovery_code_hash` VARCHAR(255) NULL AFTER `password`");
    }

    $checked = true;
}

/**
 * Memvalidasi input pendaftaran akun baru.
 * Mengembalikan pesan error string jika tidak valid, atau null jika valid.
 */
function validateRegistrationInput(
    string $username,
    string $email,
    string $password,
    string $recoveryCode
): ?string {
    $u = trim($username);
    $e = trim($email);
    $r = trim($recoveryCode);

    if (!preg_match('/^[a-zA-Z0-9_]{3,50}$/', $u)) {
        return 'Username harus terdiri dari 3–50 karakter (huruf, angka, atau garis bawah).';
    }

    if (!filter_var($e, FILTER_VALIDATE_EMAIL) || strlen($e) > 120) {
        return 'Format alamat email tidak valid.';
    }

    if (strlen($password) < 8) {
        return 'Password minimal 8 karakter.';
    }

    if (strlen($r) < 6) {
        return 'Kode pemulihan minimal 6 karakter.';
    }

    return null;
}

/**
 * Memvalidasi input reset password (Lupa Password).
 * Mengembalikan pesan error string jika tidak valid, atau null jika valid.
 */
function validatePasswordResetInput(
    string $username,
    string $email,
    string $recoveryCode,
    string $newPassword
): ?string {
    if (trim($username) === '' || trim($email) === '' || trim($recoveryCode) === '') {
        return 'Username, email, dan kode pemulihan wajib diisi.';
    }

    if (!filter_var(trim($email), FILTER_VALIDATE_EMAIL)) {
        return 'Format alamat email tidak valid.';
    }

    if (strlen($newPassword) < 8) {
        return 'Password baru minimal 8 karakter.';
    }

    return null;
}
