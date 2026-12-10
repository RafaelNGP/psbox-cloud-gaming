# Serviço de economia do Loft no Linux

A base pertence ao servidor. A primeira sessão de um XUID cria a carteira, o
layout, a coleção e o deck na mesma transação. Um banco vazio é suficiente
para testar o pacote inicial sem mexer no perfil de jogo existente.

Para testar a partir desta pasta, execute `python3 -m unittest -v`. Para
inicializar o serviço, defina `PSBOX_ECONOMY_DB` com um caminho persistente
privado e execute `python3 economy.py`. Sirva `economy:application` em um
servidor WSGI atrás de HTTPS, sem registrar cabeçalhos Authorization. O cliente
Linux aceita a origem confiável no build, por exemplo via
`-DPSBOX_LOFT_ECONOMY_ORIGIN=https://dominio-do-projeto.example`.

- POST /v1/session valida a autorização XBL diretamente no perfil Xbox e
  devolve token de sessão, XUID, saldo, itens, posições, coleção e decks.
- POST /v1/presence usa o token Bearer e o relógio do servidor. O Linux envia
  presença a cada 20 segundos em qualquer tela. O tempo coberto por aparelhos
  simultâneos conta uma vez por conta. O ganho passivo rende 1 Gold a cada
  5 minutos (300 s), com teto máximo de 100 Gold por dia UTC (ao atingir o teto,
  o acumulador passivo fica zerado até a virada UTC; ganhos ativos não entram
  nesse limite). Intervalos superiores a 60 segundos interrompem a contagem e
  preservam os segundos acumulados.
- POST /v1/uno, /v1/poker, /v1/kart e /v1/tcg validam replays determinísticos no
  servidor para economia 1:5: UNO paga 2 Gold na vitória; Poker paga 3 Gold ao
  vencer a mesa; Copa PSBox Kart paga pódio (1º / 2º / 3º) de 2 / 1 / 1 Gold em
  50cc, 4 / 3 / 2 Gold em 100cc e 9 / 7 / 5 Gold em 150cc; PSBox TCG paga
  1 / 3 / 5 / 8 Gold por vitória nos 4 tiers ranqueados (0 Gold no Modo Prática).
  Os ganhos somados de minigames (`uno:` + `poker:` + `kart:` + `tcg:`) respeitam
  os tetos `MINIGAME_HOURLY_CAP = 60` Gold na janela móvel de 1 hora e
  `MINIGAME_DAILY_CAP = 120` Gold por dia UTC.
- POST /v1/purchase aceita um item e um request_id de 32 dígitos hexadecimais
  na mesma sessão. O servidor consulta seu catálogo, debita e entrega o item
  em uma transação. Uma repetição recupera a conta sem cobrar novamente.

A integração de presença é configurável. As compras e o inventário exibidos
pelo Loft ainda usam o perfil local até a integração da interface com a API.

## Teste em TrueNAS com Docker Compose (24.10 ou posterior)

Copie esta pasta para um dataset, por exemplo /mnt/tank/psbox/loft. Crie
dois diretórios persistentes irmãos, database e tls. Conceda ao UID 10001
permissão de escrita em database e mantenha tls privado (contém a chave da CA).
Em truenas/compose.yaml troque SEU_POOL pelo pool real e 192.0.2.10 pelo IP
LAN da NAS. Use uma porta LAN livre (o exemplo usa 8443). No TrueNAS abra
Apps → Discover → Install via YAML e cole o Compose ajustado.

No Linux faça psbox.home.arpa resolver para o IP LAN da NAS. Exporte apenas
o certificado público tls/caddy/pki/authorities/local/root.crt para o cliente.
Valide primeiro com curl --cacert root.crt -X POST
https://psbox.home.arpa:8443/v1/presence (resposta esperada: HTTP 401).
Na build Linux de teste configure PSBOX_LOFT_ECONOMY_ORIGIN com essa origem
e inclua a raiz pública no pacote de CAs carregado pelo cliente, preservando
as demais raízes. O login Xbox também exige saída HTTPS da NAS. A instalação
local e o teste de presença dispensam encaminhamento de portas no roteador.

## Simulação Ko-fi no Linux

Ative `PSBOX_KOFI_TEST: "1"` no bloco `environment` do serviço `api` e
reinicie o aplicativo. Use um banco de teste. A conta entra normalmente
com Xbox. Envie `POST /v1/kofi/test-link` com o Bearer da sessão Loft
para receber um código de uso único, válido por 15 minutos.

No console do container `api`, execute `python /app/economy.py kofi-test`
com um evento JSON no stdin. Use `"type":"Donation"`, o código no campo
`message` e um `kofi_transaction_id` que comece com `test-` seguido de
32 caracteres hexadecimais minúsculos. A simulação lança 100 Gold no saldo
da conta vinculada. Reenviar o mesmo evento devolve `credited: 0`.
A interface Linux mostra o saldo na próxima atualização de presença.

## Ko-fi para o Loft em produção

O Compose de teste mantém `PSBOX_KOFI_PRODUCTION` em `"0"` e prepara a
taxa `PSBOX_KOFI_GOLD_PER_UNIT: '{"BRL":100}'`. Cada R$ 1 vale 100 Gold.
A API calcula a recompensa em centavos inteiros para preservar a precisão.

Na liberação, configure `PSBOX_KOFI_TEST: "0"`,
`PSBOX_KOFI_PRODUCTION: "1"` e o token de verificação em
`PSBOX_KOFI_VERIFICATION_TOKEN` no serviço `api`. Cadastre a URL HTTPS
pública terminada em `/v1/kofi/webhook` no Ko-fi.

O banner de apoio do TCG no Linux mostra o código associado à sessão Xbox.
O jogador usa esse código como mensagem no Ko-fi. A API valida o token,
o tipo avulso, a moeda, o código da conta e o ID da transação antes de
creditar. O mesmo ID rende Gold uma única vez.

## Stripe Checkout de teste no Linux

No painel do Stripe em modo de teste, cadastre um destino de webhook na
URL pública do Loft terminada em `/v1/stripe/test-webhook` e selecione
`checkout.session.completed`, `checkout.session.async_payment_succeeded` e `charge.refunded`.
No bloco `api.environment` do app TrueNAS, configure:

```yaml
PSBOX_STRIPE_TEST_KEY: "sk_test_..."
PSBOX_STRIPE_TEST_WEBHOOK_SECRET: "whsec_..."
PSBOX_STRIPE_TEST_RETURN_URL: "https://psboxcloudgaming.duckdns.org/v1/stripe/test-return"
```

Use a chave e o segredo do mesmo ambiente de teste. O botão de apoio no
TCG abre um checkout de teste de R$ 1,00 a R$ 1.000,00 ligado à sessão Xbox. Use o
cartão de teste 4242 4242 4242 4242, validade futura e CVC de teste.
O webhook assinado confirma o pagamento e credita 1 Gold por centavo uma vez. Reembolsos retiram o Gold correspondente. Compras exigem saldo positivo.
O Loft atualiza o saldo na próxima consulta de presença.

## Stripe em produção no Linux

Configure no bloco `api.environment` do TrueNAS:

```yaml
PSBOX_STRIPE_LIVE_ENABLED: "0"
PSBOX_STRIPE_LIVE_KEY: "rk_live_..."
PSBOX_STRIPE_LIVE_WEBHOOK_SECRET: "whsec_..."
PSBOX_STRIPE_LIVE_RETURN_URL: "https://psboxcloudgaming.duckdns.org/v1/stripe/return"
```

Cadastre o destino live `/v1/stripe/webhook` para os mesmos três eventos do
sandbox. Após reiniciar, consulte `GET /v1/stripe/status`. O resultado esperado
é `liveConfigured: true` e `liveCheckoutEnabled: false`. Esse diagnóstico
valida o formato e a presença das variáveis. Ele não consulta a Stripe.

O webhook live continua disponível durante uma pausa na abertura de checkouts
para processar pagamentos em andamento e reembolsos. As rotas, os segredos e
os registros de pagamentos são distintos por ambiente. Antes de liberar,
retire as credenciais de sandbox da instância pública, pois o sandbox desta
instância credita a mesma carteira do Loft usada durante os testes.
