# Loft Studio — checkpoint de 18/12/2026

Protótipo em desenvolvimento. O painel e o serviço de economia são mantidos separadamente em `services/loft`. Esta branch contém o cliente, o núcleo compartilhado, os testes e as instruções para gerar o módulo do painel.

## Retomar pelo editor

1. Com o serviço local configurado, abra `/loja/arcade?movel=tv_wall`. A porta do servidor de demonstração é temporária.
2. Duplique a OLED. Confira o novo ID e altere nome, cores, iluminação ambiente, faixa inferior e animação. Compare com o original e caminhe na prévia com WASD.
3. Em **Editar código**, insira o exemplo. Em **Simular multiplayer**, teste a transmissão como anfitrião e a visualização como visitante. A simulação verifica as decisões e a sincronização da sala sem abrir uma sessão de vídeo.
4. Exporte o projeto `.movel.json`, reabra e confira o ID e o código. A exportação salva o projeto localmente. Publicar móveis arbitrários para os clientes ainda está pendente.

## Implementado

- O editor usa modelos do catálogo. Há ajustes de aparência, luz, rotação e âncora de assento conforme o modelo. A prévia usa o mapa, o avatar e o renderizador C++ via WebAssembly.
- Cada FurnitureSpec contém ObjectBehavior. As TVs de parede herdam energia, foco, canal, transmissão, visualização e acesso ao console conforme o papel e os pré-requisitos. O canal é compartilhado pela sala. A energia pertence a cada TV. A camada RTC continua responsável pelo vídeo.
- O Lua opcional recebe event, guest, powered e game. Eventos disponíveis incluem interact, power_on, power_off, channel, broadcast, watch e play. O retorno é uma tabela de efeitos visuais locais. Exemplo para destacar a transmissão na TV do anfitrião.

```lua
if event == "broadcast" then
    return {stripColor = rgb(255, 65, 120), speed = 180}
end
```

- O script é executado uma vez por evento, com até 4096 bytes de fonte, 256 KiB de alocações Lua e 20 mil instruções. Sem bibliotecas de sistema, rede ou acesso às permissões da sala. O comportamento padrão continua disponível em caso de erro.
- O fliperama tem fluxo próprio de catálogo e mídia sob demanda. O cliente consulta /v1/arcade com ETag, valida hashes e limita o cache em disco. Esse fluxo ainda precisa ser generalizado para móveis.
- O cliente inclui saída pela porta em multiplayer e interações de visitantes com jogos. Revalidar o inventário individual do TCG, o retorno ao Loft solo e a persistência dos resultados do Kart em ambiente integrado.

## Build e validação

Na raiz do projeto com Zig 0.14.1 e Node com WASI, execute os comandos abaixo. Para os testes administrativos, é necessário ter o serviço local.

```sh
mkdir -p services/loft
sh tools/loft_studio/build.sh
node tools/loft_studio/test.mjs
PYTHONPATH=services/loft python3 -m unittest test_admin
```

A sessão validou a compilação desktop, testes focados de mapa, TV, console e cartucho, o módulo WASM, 27 testes administrativos e a exportação e reabertura no Chrome. A build desktop foi feita no ambiente local com alterações adicionais. A branch isolada ainda requer build limpa, validação de console e uma partida entre dois clientes reais.

## Próxima etapa

Retomar pela paridade do catálogo. Escolher um móvel de cada família, recriá-lo no painel e listar as propriedades ainda fixas no cliente. Começar com OLED, cadeira, mesa, videogame e luminária. Usar a TV como referência de herança. Manter permissões e operações de rede no núcleo. Ver também o roadmap desta branch.
