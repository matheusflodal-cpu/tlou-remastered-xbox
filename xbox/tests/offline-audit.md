# Auditar a imagem preparada da v57 no Linux x86-64

A partir da raiz do repositório, com GCC, G++, Node.js, os arquivos de desenvolvimento da zlib e o utilitário timeout instalados, execute

```sh
sh xbox/tests/run-native.sh "/caminho/probe (51).log" "/caminho/boot-linked.bin"
```

Os dois arquivos ficam fora do repositório. O segundo argumento é opcional. Com apenas o log, a suíte roda os testes nativos e cria uma tabela sintética descartável para verificar o auditor. A tabela usa os nomes registrados no log e inventa posições, tipos e ligações. A saída desse teste não mede quantas importações a imagem real resolveria.

Com os dois argumentos, a última etapa lê as tabelas G3PROBE5 em modo somente leitura. Ela verifica os tamanhos, os índices e nomes das 553 pendências, o endereço de entrada, o primeiro inicializador e as contagens da v57. Não mapeia nem executa a carga útil. O tamanho do arquivo e a coincidência dos metadados não autenticam o conteúdo da imagem.

A classificação usa o resolvedor do diagnóstico compilado no PC. A disponibilidade dos temporizadores depende da calibração do PC. O campo `previously-pending-bound` conta índices da lista antiga cujas referências possuem destino no runtime ou em um módulo vinculado. Uma única referência sem destino mantém o índice pendente. As linhas `Static` discriminam referências de função e de dados. A auditoria rejeita uma ligação de dados na 673, referências de heap ausentes e gravações de oito bytes que se sobrepõem às do heap.

Uma auditoria concluída pode ter pendências. Para confirmar a execução da 673, ainda é preciso observar no diagnóstico a entrada e o retorno de `sceLibcHeapGetTraceInfo` após o registro do heap. A comparação de dois logs reais continua disponível com

```sh
node xbox/tests/probe-regression.cjs "/caminho/probe (51).log" "/caminho/novo-probe.log"
```

## Conferir a imagem junto com a tabela de proteção

Para testar as correções em memória, forneça também a tabela correspondente.

```sh
sh xbox/tests/run-native.sh "/caminho/probe (51).log" "/caminho/boot-linked.bin" "/caminho/red-zone.bin"
```

Esta opção compara o SHA-256 da carga útil com o valor gravado na tabela antes de qualquer alteração. A coincidência indica que o par é compatível, sem certificar sua origem. A ferramenta aplica as realocações, as correções do bloco de controle da thread (TCB) e a proteção da red zone em uma cópia privada, sem executar o código da imagem. Os arquivos de entrada permanecem intactos.

As contagens de grupos e de instruções corrigidas precisam coincidir com o log da v57. O teste usa endereços locais do PC, endereços de diagnóstico para referências pendentes e um deslocamento de exemplo para o TCB do Windows. Esses valores podem diferir dos usados pelo Xbox. Uma divergência exige investigação.

Após as correções, o carregador e a auditoria comparam cada ponteiro de função do registro do heap e da consulta de rastreamento com o endereço esperado pelo runtime. O marcador `Heap function slots after patches` registra apenas a integridade desses ponteiros. A chamada e o retorno continuam dependendo dos marcadores do inicializador.

## Verificar cabeçalhos PNG

O teste nativo da importação 208 usa a zlib do Linux para criar imagens de um pixel e calcular os CRCs de referência. No Debian ou Ubuntu, o pacote de desenvolvimento é `zlib1g-dev`. O leitor compartilhado com o Xbox dispensa essa dependência.

A função `scePngDecParseHeader` lê os metadados até o início do primeiro bloco `IDAT`. A suíte verifica dimensões, cor, profundidade, entrelaçamento e transparência. Também confere se o leitor rejeita cabeçalhos truncados sem alterar a saída. A leitura bem-sucedida do cabeçalho não valida os pixels comprimidos. A importação 206, que decodifica a imagem, permanece pendente no diagnóstico.
