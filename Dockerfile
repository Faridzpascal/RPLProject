FROM php:8.2-apache

# Install ekstensi PDO MySQL dan sertifikat CA untuk koneksi SSL ke Cloud MySQL (TiDB/Aiven)
RUN apt-get update \
    && apt-get install -y --no-install-recommends ca-certificates \
    && docker-php-ext-install pdo pdo_mysql \
    && a2enmod rewrite headers \
    && rm -rf /var/lib/apt/lists/*

WORKDIR /var/www/html

# Salin file aplikasi produksi (tests/ dan .git/ dikecualikan lewat .dockerignore)
COPY backend ./backend
COPY frontend ./frontend
COPY index.php ./index.php
COPY .env.example ./.env.example

# Pastikan permission folder web rapi
RUN chown -R www-data:www-data /var/www/html

# Render menyuntikkan port dinamis via $PORT; default ke 80 jika dijalankan lokal
CMD ["sh", "-c", "PORT=${PORT:-80}; sed -i \"s/Listen 80/Listen ${PORT}/g\" /etc/apache2/ports.conf; sed -i \"s/:80>/:${PORT}>/g\" /etc/apache2/sites-available/000-default.conf; apache2-foreground"]
