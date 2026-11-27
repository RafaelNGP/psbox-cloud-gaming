FROM python:3.13-slim
RUN pip install --no-cache-dir 'gunicorn>=23,<27'
WORKDIR /app
COPY economy.py catalog.json ./
ENV HOME=/tmp PSBOX_ECONOMY_DB=/data/economy.sqlite PYTHONDONTWRITEBYTECODE=1
USER 10001:10001
CMD ["sh", "-ec", "python economy.py && exec gunicorn --bind 0.0.0.0:8000 --workers 1 --threads 8 economy:application"]
